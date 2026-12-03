#include "core/ProjectIO.h"
#include "core/Threads.h"

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace tf {

using json = nlohmann::json;

namespace {

constexpr int kMaxDepth = 64;

json vec(const Vec3& v) { return json::array({v.x, v.y, v.z}); }

Vec3 toVec(const json& j)
{
    if (!j.is_array() || j.size() != 3)
        throw GeometryError("bad vector");
    Vec3 v{j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(v[i]))
            throw GeometryError("bad number");
    return v;
}

const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Arrays are stored as base64 of their little-endian bytes.
template <class T>
std::string pack(const std::vector<T>& values)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(values.data());
    const size_t n = values.size() * sizeof(T);
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = bytes[i] << 16;
        if (i + 1 < n)
            v |= bytes[i + 1] << 8;
        if (i + 2 < n)
            v |= bytes[i + 2];
        out += kBase64[v >> 18];
        out += kBase64[(v >> 12) & 63];
        out += i + 1 < n ? kBase64[(v >> 6) & 63] : '=';
        out += i + 2 < n ? kBase64[v & 63] : '=';
    }
    return out;
}

template <class T>
std::vector<T> unpack(const std::string& text)
{
    std::string bytes;
    unsigned value = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=')
            break;
        const char* at = std::strchr(kBase64, c);
        if (!c || !at)
            throw GeometryError("bad mesh data");
        value = (value << 6) | static_cast<unsigned>(at - kBase64);
        if ((bits += 6) >= 8)
            bytes += static_cast<char>((value >> (bits -= 8)) & 255);
    }
    if (bytes.size() % sizeof(T))
        throw GeometryError("bad mesh data");
    std::vector<T> out(bytes.size() / sizeof(T));
    if (!out.empty())
        std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

// A uniquely named scratch file, removed when it goes out of scope.
struct TempFile {
    std::filesystem::path path;
    TempFile()
    {
        static std::atomic<unsigned> serial{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("tinkerfab-" + std::to_string(stamp) + "-" + std::to_string(++serial) + ".brep");
    }
    ~TempFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
    std::string utf8() const
    {
        const auto s = path.u8string();
        return {s.begin(), s.end()};
    }
};

json writeModel(const ImportedModel& m)
{
    if (m.isMesh())
        return {{"type", "mesh"}, {"vertices", pack(m.vertices)}, {"triangles", pack(m.triangles)}};
    // OCCT writes through a file: handing it a std::stream crashes on macOS when
    // its C++ runtime is not the app's.
    const TempFile file;
    if (!BRepTools::Write(m.brep, file.utf8().c_str()))
        throw GeometryError("An imported shape could not be saved.");
    std::ifstream in(file.path, std::ios::binary);
    std::ostringstream brep;
    brep << in.rdbuf();
    return {{"type", "brep"}, {"data", brep.str()}};
}

std::shared_ptr<const ImportedModel> readModel(const json& j, bool smooth)
{
    if (j.at("type") == "mesh")
        return makeMeshModel(unpack<float>(j.at("vertices").get<std::string>()),
                             unpack<std::uint32_t>(j.at("triangles").get<std::string>()), smooth);
    const TempFile file;
    std::ofstream(file.path, std::ios::binary) << j.at("data").get<std::string>();
    TopoDS_Shape shape;
    BRep_Builder builder;
    if (!BRepTools::Read(shape, file.utf8().c_str(), builder) || shape.IsNull())
        throw GeometryError("bad shape data");
    return makeBrepModel(shape);
}

json write(const Node& n)
{
    json j{{"name", n.name},
           {"kind", kindName(n.kind)},
           {"position", vec(n.position)},
           {"rotation", vec(n.rotation)},
           {"scale", vec(n.scale)},
           {"color", json::array({n.color.r, n.color.g, n.color.b})},
           {"transparency", n.transparency},
           {"hole", n.hole},
           {"visible", n.visible},
           {"locked", n.locked}};
    if (n.isGroup()) {
        j["op"] = n.op == GroupOp::Intersect ? "intersect"
                  : n.op == GroupOp::Keep    ? "keep"
                                             : "combine";
        for (const auto& c : n.children)
            j["children"].push_back(write(*c));
    } else {
        j["size"] = vec(n.size);
        j["cornerRadius"] = n.cornerRadius;
        j["sides"] = n.sides;
        j["wall"] = n.wall;
        if (n.model)
            j["model"] = writeModel(*n.model);
        if (n.clay)
            j["clay"] = true;
        if (n.thread) {
            const ThreadSpec& t = *n.thread;
            j["thread"] = {{"type", int(t.type)},     {"diameter", t.diameter},
                           {"pitch", t.pitch},        {"length", t.length},
                           {"head", int(t.head)},     {"headWidth", t.headWidth},
                           {"headHeight", t.headHeight}, {"gap", t.gap},
                           {"leftHand", t.leftHand}};
        }
        if (!n.text.empty()) {
            j["text"] = n.text;
            j["font"] = n.font;
            j["bold"] = n.bold;
        }
    }
    return j;
}

std::shared_ptr<Node> read(const json& j, int depth)
{
    if (depth > kMaxDepth)
        throw GeometryError("groups are nested too deeply");
    auto n = std::make_shared<Node>();
    n->name = j.at("name").get<std::string>();
    const auto kind = kindFromName(j.at("kind").get<std::string>());
    if (!kind)
        throw GeometryError("unknown shape type");
    n->kind = *kind;
    n->position = toVec(j.at("position"));
    n->rotation = toVec(j.at("rotation"));
    n->scale = toVec(j.at("scale"));
    for (int i = 0; i < 3; ++i)
        if (std::abs(n->scale[i]) < 1e-4)
            throw GeometryError("bad scale");
    const auto& c = j.at("color");
    n->color = {c.at(0).get<float>(), c.at(1).get<float>(), c.at(2).get<float>()};
    n->transparency = j.value("transparency", 0.0);
    n->hole = j.value("hole", false);
    n->visible = j.value("visible", true);
    n->locked = j.value("locked", false);
    if (n->isGroup()) {
        const std::string op = j.value("op", "combine");
        n->op = op == "intersect" ? GroupOp::Intersect
                : op == "keep"    ? GroupOp::Keep
                                  : GroupOp::Combine;
        for (const auto& child : j.at("children"))
            n->children.push_back(read(child, depth + 1));
    } else {
        n->size = toVec(j.at("size"));
        n->cornerRadius = j.value("cornerRadius", 0.0);
        n->sides = j.value("sides", 6);
        n->wall = j.value("wall", 2.0);
        if (n->kind == ShapeKind::Imported) {
            n->clay = j.value("clay", false);
            n->model = readModel(j.at("model"), n->clay);
        }
        if (j.contains("thread")) {
            const json& v = j.at("thread");
            ThreadSpec t;
            const int type = v.at("type").get<int>(), head = v.at("head").get<int>();
            if (type < 0 || type > 2 || head < 0 || head > 3)
                throw GeometryError("unknown thread type");
            t.type = ThreadSpec::Type(type);
            t.head = ThreadSpec::Head(head);
            t.diameter = v.at("diameter").get<double>();
            t.pitch = v.at("pitch").get<double>();
            t.length = v.at("length").get<double>();
            t.headWidth = v.at("headWidth").get<double>();
            t.headHeight = v.at("headHeight").get<double>();
            t.gap = v.at("gap").get<double>();
            t.leftHand = v.at("leftHand").get<bool>();
            n->thread = std::make_shared<const ThreadSpec>(t);
        }
        n->text = j.value("text", "");
        n->font = j.value("font", "");
        n->bold = j.value("bold", false);
    }
    return n;
}

} // namespace

std::string serializeProject(const Document& doc, const CameraState& cam)
{
    json j{{"format", "tinkerfab-project"},
           {"version", kProjectVersion},
           {"units", unitSuffix(doc.units)},
           {"snapStep", doc.snapStep},
           {"camera",
            {{"yaw", cam.yaw},
             {"pitch", cam.pitch},
             {"distance", cam.distance},
             {"target", vec(cam.target)},
             {"orthographic", cam.orthographic}}},
           {"objects", json::array()}};
    for (const auto& n : doc.nodes())
        j["objects"].push_back(write(*n));
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

Status deserializeProject(const std::string& text, Document& doc, CameraState& camera)
{
    try {
        const json j = json::parse(text);
        if (j.value("format", "") != "tinkerfab-project")
            return Status::fail("This is not a TinkerFab project file.");
        const int version = j.at("version").get<int>();
        if (version > kProjectVersion)
            return Status::fail("This project was made with a newer version of TinkerFab.");
        if (version < 1)
            return Status::fail("The project version is not recognised.");
        // Future migrations run here, upgrading `j` one version at a time.

        Document::Nodes nodes;
        for (const auto& object : j.at("objects")) {
            auto n = read(object, 0);
            validate(*n); // rebuild and check the geometry
            nodes.push_back(n);
        }
        CameraState cam;
        if (j.contains("camera")) {
            const auto& c = j["camera"];
            cam.yaw = c.value("yaw", cam.yaw);
            cam.pitch = c.value("pitch", cam.pitch);
            cam.distance = c.value("distance", cam.distance);
            if (c.contains("target"))
                cam.target = toVec(c["target"]);
            cam.orthographic = c.value("orthographic", false);
        }
        Units units = Units::Millimeters;
        const std::string suffix = j.value("units", "mm");
        for (Units u : {Units::Centimeters, Units::Inches, Units::Feet})
            if (suffix == unitSuffix(u))
                units = u;
        const double snap = j.value("snapStep", 1.0);

        doc.units = units;
        doc.snapStep = snap;
        camera = cam;
        doc.reset(std::move(nodes));
        return {};
    } catch (const json::exception&) {
        return Status::fail("The project file is damaged and could not be read.");
    } catch (const GeometryError& e) {
        return Status::fail(std::string("The project contains an invalid object: ") + e.what());
    } catch (const Standard_Failure&) {
        return Status::fail("The project contains geometry that could not be rebuilt.");
    }
}

Status saveProject(const Document& doc, const CameraState& camera,
                   const std::filesystem::path& path, bool backup)
{
    namespace fs = std::filesystem;
    fs::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        try {
            out << serializeProject(doc, camera);
        } catch (const std::exception&) {
            out.close();
            std::error_code ignored;
            fs::remove(temp, ignored);
            return Status::fail("A shape in this project could not be saved.");
        }
        out.flush();
        if (!out) {
            std::error_code ignored;
            fs::remove(temp, ignored);
            return Status::fail("The file could not be written. Check the folder and free space.");
        }
    }
    std::error_code error;
    if (backup && fs::exists(path, error)) {
        fs::path bak = path;
        bak += ".bak";
        fs::copy_file(path, bak, fs::copy_options::overwrite_existing, error);
        if (error)
            return Status::fail("The backup copy could not be made, so nothing was saved.");
    }
    fs::rename(temp, path, error);
    if (error)
        return Status::fail("The file could not be replaced: " + error.message());
    return {};
}

Status loadProject(const std::filesystem::path& path, Document& doc, CameraState& camera)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return Status::fail("The file could not be opened.");
    std::ostringstream text;
    text << in.rdbuf();
    return deserializeProject(text.str(), doc, camera);
}

} // namespace tf
