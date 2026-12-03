#include "core/ThreeMf.h"

#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <pugixml.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace tf {

namespace {

constexpr std::size_t kMaxUnpacked = 600u * 1024 * 1024;

std::uint32_t le(const std::string& d, std::size_t at, int bytes)
{
    if (at + bytes > d.size())
        throw GeometryError("The 3MF file is damaged.");
    std::uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i)
        v = (v << 8) | static_cast<unsigned char>(d[at + i]);
    return v;
}

void put(std::string& out, std::uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out += static_cast<char>((v >> (8 * i)) & 255);
}

std::uint32_t crc(const std::string& s)
{
    return static_cast<std::uint32_t>(
        crc32(0, reinterpret_cast<const Bytef*>(s.data()), static_cast<uInt>(s.size())));
}

} // namespace

ZipEntries readZip(const std::string& d)
{
    const auto damaged = [] { return GeometryError("The 3MF file is damaged."); };
    // The end record sits at the back, before an optional comment.
    std::size_t end = std::string::npos;
    if (d.size() >= 22)
        end = d.rfind("PK\x05\x06", d.size() - 22);
    if (end == std::string::npos)
        throw GeometryError("This is not a 3MF file.");
    const std::uint32_t count = le(d, end + 10, 2);
    std::size_t at = le(d, end + 16, 4), total = 0;

    ZipEntries out;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (le(d, at, 4) != 0x02014b50)
            throw damaged();
        const std::uint32_t method = le(d, at + 10, 2), packed = le(d, at + 20, 4),
                            size = le(d, at + 24, 4), nameLength = le(d, at + 28, 2),
                            local = le(d, at + 42, 4);
        const std::string name = d.substr(at + 46, nameLength);
        at += 46 + nameLength + le(d, at + 30, 2) + le(d, at + 32, 2);
        // Only the model and its relationships matter; skip thumbnails and such.
        const bool wanted = name.ends_with(".model") || name.ends_with(".rels") ||
                            name == "[Content_Types].xml";
        if (!wanted)
            continue;
        if ((total += size) > kMaxUnpacked)
            throw GeometryError("The 3MF file is too large to import.");
        const std::size_t start = local + 30 + le(d, local + 26, 2) + le(d, local + 28, 2);
        if (start > d.size() || packed > d.size() - start)
            throw damaged();
        std::string content(size, '\0');
        if (method == 0 && packed == size) {
            content = d.substr(start, size);
        } else if (method == 8) {
            z_stream z{};
            if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
                throw damaged();
            z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(d.data() + start));
            z.avail_in = packed;
            z.next_out = reinterpret_cast<Bytef*>(content.data());
            z.avail_out = size;
            const int result = inflate(&z, Z_FINISH);
            const bool whole = result == Z_STREAM_END && z.total_out == size;
            inflateEnd(&z);
            if (!whole)
                throw damaged();
        } else {
            throw GeometryError("The 3MF file uses a compression that is not supported.");
        }
        out[name] = std::move(content);
    }
    return out;
}

std::string writeZip(const ZipEntries& entries)
{
    std::string out, directory;
    for (const auto& [name, content] : entries) {
        z_stream z{};
        if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                         Z_DEFAULT_STRATEGY) != Z_OK)
            throw GeometryError("The 3MF file could not be compressed.");
        std::string packed(deflateBound(&z, static_cast<uLong>(content.size())), '\0');
        z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(content.data()));
        z.avail_in = static_cast<uInt>(content.size());
        z.next_out = reinterpret_cast<Bytef*>(packed.data());
        z.avail_out = static_cast<uInt>(packed.size());
        const int result = deflate(&z, Z_FINISH);
        packed.resize(z.total_out);
        deflateEnd(&z);
        if (result != Z_STREAM_END)
            throw GeometryError("The 3MF file could not be compressed.");

        // Fields shared by the local header and the directory entry.
        std::string common;
        put(common, 20, 2);
        put(common, 0, 2);
        put(common, 8, 2);           // deflate
        put(common, 0, 2);           // time
        put(common, (46 << 9) | (1 << 5) | 1, 2); // fixed date, for repeatable files
        put(common, crc(content), 4);
        put(common, static_cast<std::uint32_t>(packed.size()), 4);
        put(common, static_cast<std::uint32_t>(content.size()), 4);
        put(common, static_cast<std::uint32_t>(name.size()), 2);
        put(common, 0, 2);

        const auto offset = static_cast<std::uint32_t>(out.size());
        put(out, 0x04034b50, 4);
        out += common + name + packed;
        put(directory, 0x02014b50, 4);
        put(directory, 20, 2);
        directory += common;
        put(directory, 0, 2); // comment
        put(directory, 0, 2); // disk
        put(directory, 0, 2);
        put(directory, 0, 4);
        put(directory, offset, 4);
        directory += name;
    }
    const auto start = static_cast<std::uint32_t>(out.size());
    out += directory;
    put(out, 0x06054b50, 4);
    put(out, 0, 4);
    put(out, static_cast<std::uint32_t>(entries.size()), 2);
    put(out, static_cast<std::uint32_t>(entries.size()), 2);
    put(out, static_cast<std::uint32_t>(directory.size()), 4);
    put(out, start, 4);
    put(out, 0, 2);
    return out;
}

namespace {

// Local element/attribute name without any namespace prefix.
bool named(const char* name, const char* wanted)
{
    const char* colon = std::strrchr(name, ':');
    return std::strcmp(colon ? colon + 1 : name, wanted) == 0;
}

pugi::xml_node child(const pugi::xml_node& n, const char* name)
{
    for (const auto& c : n.children())
        if (named(c.name(), name))
            return c;
    return {};
}

std::string attribute(const pugi::xml_node& n, const char* name)
{
    for (const auto& a : n.attributes())
        if (named(a.name(), name))
            return a.value();
    return {};
}

double number(const char* text)
{
    // 3MF always uses a dot, whatever the computer's language.
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double v = 0;
    if (!(in >> v) || !std::isfinite(v))
        throw GeometryError("The 3MF file contains a bad number.");
    return v;
}

// 3MF transforms act on row vectors: twelve numbers, translation last.
Affine transformOf(const pugi::xml_node& n)
{
    Affine a;
    const std::string text = attribute(n, "transform");
    if (text.empty())
        return a;
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double v[12];
    for (double& x : v)
        if (!(in >> x) || !std::isfinite(x))
            throw GeometryError("The 3MF file contains a bad transform.");
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            a.linear.m[row][col] = v[3 * col + row];
    a.translation = {v[9], v[10], v[11]};
    return a;
}

class Reader {
public:
    explicit Reader(ZipEntries entries) : entries_(std::move(entries)) {}

    // Append object `id` of model `path`, placed by the chain of transforms.
    void add(const std::string& path, const std::string& id, const std::vector<Affine>& chain,
             MeshData& out, int depth)
    {
        if (depth > 16 || ++visits_ > 10000)
            throw GeometryError("The 3MF file nests its parts too deeply.");
        const pugi::xml_node model = this->model(path);
        for (const auto& object : child(model, "resources").children()) {
            if (!named(object.name(), "object") || attribute(object, "id") != id)
                continue;
            if (const auto mesh = child(object, "mesh"))
                append(mesh, chain, out);
            for (const auto& c : child(object, "components").children()) {
                std::vector<Affine> next{transformOf(c)};
                next.insert(next.end(), chain.begin(), chain.end());
                std::string other = attribute(c, "path"); // production extension
                if (!other.empty() && other.front() == '/')
                    other.erase(0, 1);
                add(other.empty() ? path : other, attribute(c, "objectid"), next, out, depth + 1);
            }
            if (out.name.empty())
                out.name = attribute(object, "name");
            return;
        }
        throw GeometryError("The 3MF file refers to a part it does not contain.");
    }

    pugi::xml_node model(const std::string& path)
    {
        auto it = documents_.find(path);
        if (it == documents_.end()) {
            const auto entry = entries_.find(path);
            if (entry == entries_.end())
                throw GeometryError("The 3MF file is missing its model.");
            it = documents_.emplace(path, std::make_unique<pugi::xml_document>()).first;
            if (!it->second->load_buffer(entry->second.data(), entry->second.size()))
                throw GeometryError("The 3MF file's model is damaged.");
        }
        return child(*it->second, "model");
    }

    // The model named by the package relationships.
    std::string rootPath() const
    {
        if (const auto rels = entries_.find("_rels/.rels"); rels != entries_.end()) {
            pugi::xml_document doc;
            doc.load_buffer(rels->second.data(), rels->second.size());
            for (const auto& r : child(doc, "Relationships").children())
                if (attribute(r, "Type").ends_with("3dmodel")) {
                    std::string target = attribute(r, "Target");
                    if (!target.empty() && target.front() == '/')
                        target.erase(0, 1);
                    return target;
                }
        }
        return "3D/3dmodel.model";
    }

private:
    void append(const pugi::xml_node& mesh, const std::vector<Affine>& chain, MeshData& out)
    {
        const auto base = static_cast<std::uint32_t>(out.vertices.size() / 3);
        bool mirrored = false;
        for (const Affine& a : chain)
            mirrored ^= a.linear.determinant() < 0;
        for (const auto& v : child(mesh, "vertices").children()) {
            Vec3 p{number(v.attribute("x").value()), number(v.attribute("y").value()),
                   number(v.attribute("z").value())};
            for (const Affine& a : chain)
                p = a.apply(p);
            out.vertices.insert(out.vertices.end(), {float(p.x), float(p.y), float(p.z)});
            if (out.vertices.size() / 3 > 3 * kMaxImportTriangles)
                throw GeometryError("The 3MF file is too detailed to import.");
        }
        const auto count = static_cast<std::uint32_t>(out.vertices.size() / 3) - base;
        for (const auto& t : child(mesh, "triangles").children()) {
            std::uint32_t v[3];
            const char* const names[3] = {"v1", "v2", "v3"};
            for (int k = 0; k < 3; ++k) {
                const auto a = t.attribute(names[k]);
                v[k] = a.as_uint(count);
                if (!a || v[k] >= count)
                    throw GeometryError("The 3MF file refers to a point that does not exist.");
            }
            if (mirrored)
                std::swap(v[1], v[2]);
            if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2])
                continue;
            out.triangles.insert(out.triangles.end(), {base + v[0], base + v[1], base + v[2]});
            if (out.triangles.size() / 3 > kMaxImportTriangles)
                throw GeometryError("The mesh has more than a million triangles. Simplify it first.");
        }
    }

    ZipEntries entries_;
    std::map<std::string, std::unique_ptr<pugi::xml_document>> documents_;
    int visits_ = 0;
};

std::string colourText(const Color& c)
{
    char text[8];
    std::snprintf(text, sizeof text, "#%02X%02X%02X", int(c.r * 255 + 0.5f),
                  int(c.g * 255 + 0.5f), int(c.b * 255 + 0.5f));
    return text;
}

struct StringWriter : pugi::xml_writer {
    std::string text;
    void write(const void* data, size_t size) override
    {
        text.append(static_cast<const char*>(data), size);
    }
};

} // namespace

namespace {
// One object that is not a keep-parts group, placed by `outer` after its own
// transform.
MeshData tessellatePart(const Node& node, const Affine& outer)
{
    MeshData out;
    std::map<std::array<long long, 3>, std::uint32_t> index;
    auto vertex = [&](const Vec3& p) {
        const std::array<long long, 3> key{std::llround(p.x * 1e4), std::llround(p.y * 1e4),
                                           std::llround(p.z * 1e4)};
        const auto [it, added] =
            index.emplace(key, static_cast<std::uint32_t>(out.vertices.size() / 3));
        if (added)
            out.vertices.insert(out.vertices.end(), {float(p.x), float(p.y), float(p.z)});
        return it->second;
    };
    auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (a != b && b != c && a != c)
            out.triangles.insert(out.triangles.end(), {a, b, c});
    };

    if (node.kind == ShapeKind::Imported && node.model->isMesh()) {
        // Already triangles: place them, no geometry kernel needed.
        const ImportedModel& m = *node.model;
        const Affine place = outer * node.transform();
        const bool mirrored = place.linear.determinant() < 0;
        std::vector<std::uint32_t> mapped;
        for (std::size_t i = 0; i < m.vertices.size(); i += 3)
            mapped.push_back(vertex(place.apply(
                {m.vertices[i] * node.size.x / m.size.x, m.vertices[i + 1] * node.size.y / m.size.y,
                 m.vertices[i + 2] * node.size.z / m.size.z})));
        for (std::size_t t = 0; t + 2 < m.triangles.size(); t += 3)
            triangle(mapped[m.triangles[t]], mapped[m.triangles[t + (mirrored ? 2 : 1)]],
                     mapped[m.triangles[t + (mirrored ? 1 : 2)]]);
        return out;
    }

    const TopoDS_Shape shape =
        BRepBuilderAPI_Copy(applyAffine(worldShape(node), outer)).Shape();
    BRepMesh_IncrementalMesh mesher(shape, 0.02, false, 0.15, false);
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        TopLoc_Location location;
        const auto tri = BRep_Tool::Triangulation(face, location);
        if (tri.IsNull())
            throw GeometryError("A surface of \"" + node.name + "\" could not be triangulated.");
        std::vector<std::uint32_t> mapped;
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const gp_Pnt p = tri->Node(i).Transformed(location.Transformation());
            mapped.push_back(vertex({p.X(), p.Y(), p.Z()}));
        }
        const bool reversed = face.Orientation() == TopAbs_REVERSED;
        for (int i = 1; i <= tri->NbTriangles(); ++i) {
            int a, b, c;
            tri->Triangle(i).Get(a, b, c);
            if (reversed)
                std::swap(b, c);
            triangle(mapped[a - 1], mapped[b - 1], mapped[c - 1]);
        }
    }
    return out;
}

// What an export writes: every visible solid, with the parts of a keep-parts
// group listed one by one so each keeps its name and colour.
struct Placed {
    const Node* node;
    Affine outer;
};
std::vector<Placed> exportable(const std::vector<NodePtr>& nodes)
{
    std::vector<Placed> out;
    for (const auto& n : nodes)
        if (n->visible && !n->hole)
            forEachPart(*n, [&](const Node& part, const Affine& outer, bool hole) {
                if (!hole)
                    out.push_back({&part, outer});
            });
    return out;
}
} // namespace

MeshData tessellate3d(const Node& node)
{
    MeshData out;
    forEachPart(node, [&](const Node& part, const Affine& outer, bool hole) {
        if (hole != node.hole) // a hole inside a solid group adds nothing
            return;
        const MeshData one = tessellatePart(part, outer);
        const auto first = static_cast<std::uint32_t>(out.vertices.size() / 3);
        out.vertices.insert(out.vertices.end(), one.vertices.begin(), one.vertices.end());
        for (std::uint32_t i : one.triangles)
            out.triangles.push_back(first + i);
    });
    return out;
}

std::vector<MeshData> read3mf(const std::string& data)
{
    Reader reader(readZip(data));
    const std::string root = reader.rootPath();
    const pugi::xml_node model = reader.model(root);
    if (!model)
        throw GeometryError("The 3MF file has no model.");

    const std::string unit = attribute(model, "unit");
    const double mm = unit == "micron"       ? 0.001
                      : unit == "centimeter" ? 10
                      : unit == "inch"       ? 25.4
                      : unit == "foot"       ? 304.8
                      : unit == "meter"      ? 1000
                                             : 1;
    std::vector<MeshData> out;
    std::size_t total = 0;
    for (const auto& item : child(model, "build").children()) {
        if (!named(item.name(), "item"))
            continue;
        Affine scale;
        scale.linear = scaleMatrix({mm, mm, mm});
        MeshData mesh;
        reader.add(root, attribute(item, "objectid"), {transformOf(item), scale}, mesh, 0);
        total += mesh.triangles.size() / 3;
        if (total > kMaxImportTriangles || out.size() >= 500)
            throw GeometryError("The 3MF file is too detailed to import.");
        if (!mesh.triangles.empty())
            out.push_back(std::move(mesh));
    }
    if (out.empty())
        throw GeometryError("The 3MF file has nothing on its build plate.");
    return out;
}

void exportObj(const std::vector<NodePtr>& nodes, const std::filesystem::path& path)
{
    // Spaces in a material file's name upset many programs.
    std::filesystem::path materialPath = path;
    materialPath.replace_extension(".mtl");
    auto u8 = materialPath.filename().u8string();
    std::string materialName(u8.begin(), u8.end());
    std::replace(materialName.begin(), materialName.end(), ' ', '_');
    materialPath.replace_filename(
        std::u8string(materialName.begin(), materialName.end()));

    std::ostringstream obj, mtl;
    obj.imbue(std::locale::classic());
    mtl.imbue(std::locale::classic());
    obj.precision(9);
    obj << "# TinkerFab, millimetres, Z up\nmtllib " << materialName << "\n";
    std::size_t first = 1; // OBJ counts vertices from one, across all objects
    int count = 0;
    try {
        for (const auto& [n, outer] : exportable(nodes)) {
            const MeshData mesh = tessellatePart(*n, outer);
            ++count;
            std::string name = n->name;
            for (char& c : name)
                if (std::isspace(static_cast<unsigned char>(c)))
                    c = '_';
            mtl << "newmtl colour" << count << "\nKd " << n->color.r << ' ' << n->color.g << ' '
                << n->color.b << "\n";
            obj << "o " << name << "\nusemtl colour" << count << "\n";
            for (std::size_t i = 0; i < mesh.vertices.size(); i += 3)
                obj << "v " << mesh.vertices[i] << ' ' << mesh.vertices[i + 1] << ' '
                    << mesh.vertices[i + 2] << "\n";
            for (std::size_t i = 0; i < mesh.triangles.size(); i += 3)
                obj << "f " << first + mesh.triangles[i] << ' ' << first + mesh.triangles[i + 1]
                    << ' ' << first + mesh.triangles[i + 2] << "\n";
            first += mesh.vertices.size() / 3;
        }
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not triangulate these shapes.");
    }
    if (count == 0)
        throw GeometryError("There is nothing to export. Holes and hidden objects are skipped.");
    for (const auto& [file, text] : {std::pair{path, obj.str()}, std::pair{materialPath, mtl.str()}}) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        out.flush();
        if (!out)
            throw GeometryError("The OBJ file could not be written.");
    }
}

// Written straight from triangles: going through the geometry kernel froze the
// app on detailed (sculpted or imported) models.
void exportStl(const std::vector<NodePtr>& nodes, const std::filesystem::path& path, bool ascii)
{
    if (exportable(nodes).empty())
        throw GeometryError("There is nothing to export. Holes and hidden objects are skipped.");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        throw GeometryError("The STL file could not be written.");
    out.imbue(std::locale::classic());
    out.precision(9);
    std::uint32_t total = 0;
    if (ascii) {
        out << "solid tinkerfab\n";
    } else {
        char header[84] = "TinkerFab binary STL, millimetres"; // count filled in at the end
        out.write(header, sizeof header);
    }
    try {
        for (const auto& [n, outer] : exportable(nodes)) {
            const MeshData mesh = tessellatePart(*n, outer);
            for (std::size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
                float v[4][3]; // normal, then the corners
                for (int c = 0; c < 3; ++c)
                    std::memcpy(v[c + 1], &mesh.vertices[3 * mesh.triangles[t + c]], sizeof v[0]);
                auto point = [&](int c) { return Vec3{v[c][0], v[c][1], v[c][2]}; };
                const Vec3 normal = normalized(cross(point(2) - point(1), point(3) - point(1)));
                for (int k = 0; k < 3; ++k)
                    v[0][k] = float(normal[k]);
                if (ascii) {
                    out << "facet normal " << v[0][0] << ' ' << v[0][1] << ' ' << v[0][2]
                        << "\n outer loop\n";
                    for (int c = 1; c < 4; ++c)
                        out << "  vertex " << v[c][0] << ' ' << v[c][1] << ' ' << v[c][2] << "\n";
                    out << " endloop\nendfacet\n";
                } else {
                    const std::uint16_t attribute = 0;
                    out.write(reinterpret_cast<const char*>(v), sizeof v);
                    out.write(reinterpret_cast<const char*>(&attribute), sizeof attribute);
                }
                ++total;
            }
        }
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not triangulate these shapes.");
    }
    if (ascii) {
        out << "endsolid tinkerfab\n";
    } else {
        out.seekp(80); // every platform we build for is little-endian, as STL is
        out.write(reinterpret_cast<const char*>(&total), sizeof total);
    }
    out.flush();
    if (!out)
        throw GeometryError("The STL file could not be written.");
}

void export3mf(const std::vector<NodePtr>& nodes, const std::filesystem::path& path)
{
    pugi::xml_document doc;
    auto model = doc.append_child("model");
    model.append_attribute("unit") = "millimeter";
    model.append_attribute("xmlns") = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02";
    auto resources = model.append_child("resources");
    auto materials = resources.append_child("basematerials");
    materials.append_attribute("id") = 1;
    auto build = model.append_child("build");

    auto decimal = [](float v) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out.precision(9);
        out << v;
        return out.str();
    };

    int count = 0;
    try {
        for (const auto& [n, outer] : exportable(nodes)) {
            const MeshData mesh = tessellatePart(*n, outer);
            auto base = materials.append_child("base");
            base.append_attribute("name") = n->name.c_str();
            base.append_attribute("displaycolor") = colourText(n->color).c_str();

            auto object = resources.append_child("object");
            object.append_attribute("id") = count + 2;
            object.append_attribute("type") = "model";
            object.append_attribute("name") = n->name.c_str();
            object.append_attribute("pid") = 1;
            object.append_attribute("pindex") = count;
            auto body = object.append_child("mesh");
            auto vertices = body.append_child("vertices");
            for (std::size_t i = 0; i < mesh.vertices.size(); i += 3) {
                auto v = vertices.append_child("vertex");
                v.append_attribute("x") = decimal(mesh.vertices[i]).c_str();
                v.append_attribute("y") = decimal(mesh.vertices[i + 1]).c_str();
                v.append_attribute("z") = decimal(mesh.vertices[i + 2]).c_str();
            }
            auto triangles = body.append_child("triangles");
            for (std::size_t i = 0; i < mesh.triangles.size(); i += 3) {
                auto t = triangles.append_child("triangle");
                t.append_attribute("v1") = mesh.triangles[i];
                t.append_attribute("v2") = mesh.triangles[i + 1];
                t.append_attribute("v3") = mesh.triangles[i + 2];
            }
            build.append_child("item").append_attribute("objectid") = count + 2;
            ++count;
        }
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not triangulate these shapes.");
    }
    if (count == 0)
        throw GeometryError("There is nothing to export. Holes and hidden objects are skipped.");

    // Not a std::stream: on macOS the library may use a different C++ runtime.
    StringWriter xml;
    doc.save(xml, "", pugi::format_raw, pugi::encoding_utf8);
    const std::string zip = writeZip(
        {{"[Content_Types].xml",
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
          "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
          "<Default Extension=\"rels\" "
          "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
          "<Default Extension=\"model\" "
          "ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>"},
         {"_rels/.rels",
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
          "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
          "<Relationship Id=\"rel0\" Target=\"/3D/3dmodel.model\" "
          "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>"
          "</Relationships>"},
         {"3D/3dmodel.model", xml.text}});
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(zip.data(), static_cast<std::streamsize>(zip.size()));
    out.flush();
    if (!out)
        throw GeometryError("The 3MF file could not be written.");
}

} // namespace tf
