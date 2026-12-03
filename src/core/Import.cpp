#include "core/Import.h"
#include "core/ThreeMf.h"

#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Builder.hxx>
#include <Geom_BezierCurve.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_PrinterOStream.hxx>
#include <STEPControl_Reader.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Pln.hxx>

#define NANOSVG_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "nanosvg.h"
#ifdef _MSC_VER
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace tf {

namespace {

constexpr std::uintmax_t kMaxFileBytes = 250u * 1024 * 1024;

std::string readFile(const std::filesystem::path& path)
{
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (error)
        throw GeometryError("The file could not be opened.");
    if (bytes > kMaxFileBytes)
        throw GeometryError("The file is too large to import (over 250 MB).");
    std::ifstream in(path, std::ios::binary);
    std::string data(static_cast<size_t>(bytes), '\0');
    if (!in || !in.read(data.data(), static_cast<std::streamsize>(bytes)))
        throw GeometryError("The file could not be read.");
    return data;
}

// Collects triangles, merging identical corners so shared edges are known.
class MeshBuilder {
public:
    std::uint32_t vertex(double x, double y, double z)
    {
        for (double v : {x, y, z})
            if (!std::isfinite(v) || std::abs(v) > 1e6)
                throw GeometryError("The file contains impossible coordinates.");
        const std::array<std::int64_t, 3> key{std::llround(x * 1e4), std::llround(y * 1e4),
                                              std::llround(z * 1e4)};
        const auto [it, added] =
            index_.emplace(key, static_cast<std::uint32_t>(vertices.size() / 3));
        if (added)
            vertices.insert(vertices.end(), {float(x), float(y), float(z)});
        return it->second;
    }
    void triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c)
    {
        if (a == b || b == c || a == c)
            return; // collapsed
        if (triangles.size() / 3 >= kMaxImportTriangles)
            throw GeometryError("The mesh has more than a million triangles. Simplify it first.");
        triangles.insert(triangles.end(), {a, b, c});
    }
    std::vector<float> vertices;
    std::vector<std::uint32_t> triangles;

private:
    std::map<std::array<std::int64_t, 3>, std::uint32_t> index_;
};

void readStl(const std::string& data, double unit, MeshBuilder& mesh)
{
    std::uint32_t count = 0;
    if (data.size() >= 84)
        std::memcpy(&count, data.data() + 80, 4);
    // Binary files may also begin with "solid", so go by the length.
    const bool binary = data.size() >= 84 && data.size() == 84 + 50ull * count;
    if (binary) {
        for (std::uint32_t t = 0; t < count; ++t) {
            std::uint32_t v[3];
            for (int k = 0; k < 3; ++k) {
                float p[3];
                std::memcpy(p, data.data() + 84 + 50ull * t + 12 + 12 * k, 12);
                v[k] = mesh.vertex(p[0] * unit, p[1] * unit, p[2] * unit);
            }
            mesh.triangle(v[0], v[1], v[2]);
        }
        return;
    }
    std::istringstream in(data);
    in.imbue(std::locale::classic());
    std::string word;
    std::vector<std::uint32_t> corners;
    while (in >> word) {
        if (word != "vertex")
            continue;
        double x, y, z;
        if (!(in >> x >> y >> z))
            throw GeometryError("The STL file is damaged.");
        corners.push_back(mesh.vertex(x * unit, y * unit, z * unit));
        if (corners.size() == 3) {
            mesh.triangle(corners[0], corners[1], corners[2]);
            corners.clear();
        }
    }
}

void readObj(const std::string& data, double unit, MeshBuilder& mesh)
{
    std::istringstream in(data);
    std::string line;
    std::vector<std::uint32_t> points;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        std::string tag;
        row >> tag;
        if (tag == "v") {
            double x, y, z;
            if (!(row >> x >> y >> z))
                throw GeometryError("The OBJ file is damaged.");
            points.push_back(mesh.vertex(x * unit, y * unit, z * unit));
        } else if (tag == "f") {
            std::vector<std::uint32_t> face;
            std::string corner;
            while (row >> corner) {
                long i = std::strtol(corner.c_str(), nullptr, 10); // "7/1/3" -> 7
                if (i < 0)
                    i += static_cast<long>(points.size()) + 1;
                if (i < 1 || i > static_cast<long>(points.size()))
                    throw GeometryError("The OBJ file refers to a point that does not exist.");
                face.push_back(points[i - 1]);
            }
            for (size_t k = 2; k < face.size(); ++k)
                mesh.triangle(face[0], face[k - 1], face[k]);
        }
    }
}

std::shared_ptr<const ImportedModel> readStep(const std::filesystem::path& path)
{
    // OCCT prints transfer statistics to stdout by default.
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_PrinterOStream));
    STEPControl_Reader reader;
    const auto name = path.u8string(); // OCCT takes UTF-8 file names
    if (reader.ReadFile(std::string(name.begin(), name.end()).c_str()) != IFSelect_RetDone)
        throw GeometryError("The STEP file could not be read.");
    reader.TransferRoots();
    const TopoDS_Shape all = reader.OneShape();
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    int count = 0;
    for (auto type : {TopAbs_SOLID, TopAbs_SHELL}) {
        if (count || all.IsNull())
            break;
        for (TopExp_Explorer ex(all, type); ex.More(); ex.Next(), ++count)
            builder.Add(compound, ex.Current());
    }
    if (!count)
        throw GeometryError("The STEP file contains no solid or surface shapes.");
    return makeBrepModel(compound);
}

// ---- SVG ------------------------------------------------------------------

struct Contour {
    TopoDS_Wire wire;
    std::vector<std::pair<double, double>> outline; // sampled, for nesting tests
    double area = 0;                                // signed, CCW positive
};

bool inside(const Contour& c, std::pair<double, double> p)
{
    bool in = false;
    const auto& o = c.outline;
    for (size_t i = 0, j = o.size() - 1; i < o.size(); j = i++)
        if ((o[i].second > p.second) != (o[j].second > p.second) &&
            p.first < (o[j].first - o[i].first) * (p.second - o[i].second) /
                              (o[j].second - o[i].second) +
                          o[i].first)
            in = !in;
    return in;
}

std::optional<Contour> contour(const Outline& path)
{
    BRepBuilderAPI_MakeWire wire;
    Contour out;
    if (path.size() < 4)
        return std::nullopt;
    auto point = [&](size_t i) { return gp_Pnt(path[i][0], path[i][1], 0); };
    const gp_Pnt first = point(0);
    gp_Pnt last = first;
    int edges = 0;
    // Rounding leaves ends a hair from the start, which would leave the wire
    // open: treat anything that close as the start itself.
    auto snap = [&](const gp_Pnt& p) { return p.Distance(first) < 1e-3 ? first : p; };
    auto line = [&](const gp_Pnt& to) {
        if (last.Distance(to) < 1e-3)
            return;
        wire.Add(BRepBuilderAPI_MakeEdge(last, to).Edge());
        last = to;
        ++edges;
    };
    for (size_t i = 0; i + 3 < path.size(); i += 3) {
        const gp_Pnt a = last, b = point(i + 1), c = point(i + 2), d = snap(point(i + 3));
        auto offLine = [&](const gp_Pnt& p) {
            const gp_Vec along(a, d), to(a, p);
            return along.Magnitude() < 1e-6 ? to.Magnitude()
                                            : along.Crossed(to).Magnitude() / along.Magnitude();
        };
        for (int k = 1; k <= 8; ++k) {
            const double t = k / 8.0, u = 1 - t;
            out.outline.emplace_back(
                u * u * u * a.X() + 3 * u * u * t * b.X() + 3 * u * t * t * c.X() +
                    t * t * t * d.X(),
                u * u * u * a.Y() + 3 * u * u * t * b.Y() + 3 * u * t * t * c.Y() +
                    t * t * t * d.Y());
        }
        if (offLine(b) < 1e-3 && offLine(c) < 1e-3) {
            line(d);
        } else {
            TColgp_Array1OfPnt poles(1, 4);
            poles(1) = a, poles(2) = b, poles(3) = c, poles(4) = d;
            wire.Add(BRepBuilderAPI_MakeEdge(Handle(Geom_Curve)(new Geom_BezierCurve(poles)))
                         .Edge());
            last = d;
            ++edges;
        }
    }
    line(first); // SVG fills close open outlines
    if (!edges || !wire.IsDone() || out.outline.size() < 3)
        return std::nullopt;
    for (size_t i = 0, j = out.outline.size() - 1; i < out.outline.size(); j = i++)
        out.area += (out.outline[j].first * out.outline[i].second -
                     out.outline[i].first * out.outline[j].second) /
                    2;
    if (std::abs(out.area) < 1e-4)
        return std::nullopt;
    out.wire = wire.Wire();
    return out;
}

// Turn a set of outlines into extruded solids, honouring the fill rule.
void extrude(const std::vector<Contour>& contours, bool evenOdd, double height,
             TopTools_ListOfShape& solids, int& skipped)
{
    const size_t n = contours.size();
    std::vector<std::vector<size_t>> around(n); // contours enclosing each one
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j)
            if (i != j && std::abs(contours[j].area) > std::abs(contours[i].area) &&
                inside(contours[j], contours[i].outline.front()))
                around[i].push_back(j);

    std::vector<int> role(n, 0); // +1 outer boundary, -1 hole
    for (size_t i = 0; i < n; ++i) {
        int outside = 0;
        for (size_t j : around[i])
            outside += evenOdd ? 1 : (contours[j].area > 0 ? 1 : -1);
        const int within = outside + (evenOdd ? 1 : (contours[i].area > 0 ? 1 : -1));
        const auto filled = [&](int w) { return evenOdd ? (w & 1) != 0 : w != 0; };
        if (filled(within) != filled(outside))
            role[i] = filled(within) ? 1 : -1;
    }
    for (size_t i = 0; i < n; ++i) {
        if (role[i] != 1)
            continue;
        auto oriented = [](const Contour& c, bool ccw) {
            TopoDS_Wire w = c.wire;
            if ((c.area > 0) != ccw)
                w.Reverse();
            return w;
        };
        BRepBuilderAPI_MakeFace face(gp_Pln(), oriented(contours[i], true), true);
        for (size_t h = 0; h < n; ++h) {
            if (role[h] != -1 || std::find(around[h].begin(), around[h].end(), i) == around[h].end())
                continue;
            // The hole belongs to the smallest outline around it.
            bool nearest = true;
            for (size_t j : around[h])
                nearest &= !(role[j] == 1 && std::abs(contours[j].area) <
                                                 std::abs(contours[i].area));
            if (nearest)
                face.Add(oriented(contours[h], false));
        }
        if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid()) {
            ++skipped; // usually an outline that crosses itself
            continue;
        }
        if (height > 0)
            solids.Append(BRepPrimAPI_MakePrism(face.Face(), gp_Vec(0, 0, height)).Shape());
        else
            solids.Append(face.Face());
    }
}

// Join extruded pieces into one shape.
std::shared_ptr<const ImportedModel> joined(const TopTools_ListOfShape& solids)
{
    TopoDS_Shape result = solids.First();
    if (solids.Size() > 1) {
        TopTools_ListOfShape arguments, tools = solids;
        arguments.Append(tools.First());
        tools.RemoveFirst();
        BRepAlgoAPI_Fuse fuse;
        fuse.SetArguments(arguments);
        fuse.SetTools(tools);
        fuse.Build();
        if (!fuse.IsDone() || fuse.HasErrors())
            throw GeometryError("The outlines could not be joined.");
        ShapeUpgrade_UnifySameDomain unify(fuse.Shape());
        unify.Build();
        result = unify.Shape();
    }
    return makeBrepModel(result);
}

std::shared_ptr<const ImportedModel> readSvg(std::string data, double height, std::string& note)
{
    const bool hasText = data.find("<text") != std::string::npos;
    std::unique_ptr<NSVGimage, void (*)(NSVGimage*)> image(nsvgParse(data.data(), "mm", 96),
                                                           nsvgDelete);
    if (!image)
        throw GeometryError("The SVG file could not be read.");

    TopTools_ListOfShape solids;
    std::vector<Contour> outlines; // stroke-only closed paths, nested as drawn
    int skipped = 0, lines = 0, total = 0;
    for (const NSVGshape* shape = image->shapes; shape; shape = shape->next) {
        if (!(shape->flags & NSVG_FLAGS_VISIBLE))
            continue;
        const bool filled = shape->fill.type != NSVG_PAINT_NONE;
        std::vector<Contour> contours;
        for (const NSVGpath* path = shape->paths; path; path = path->next) {
            if (!filled && !path->closed) {
                ++lines;
                continue;
            }
            if ((total += path->npts / 3) > 20000)
                throw GeometryError("This drawing is too detailed to import. Simplify it first.");
            Outline outline; // SVG's Y axis points down
            for (int i = 0; i < path->npts; ++i)
                outline.push_back({path->pts[2 * i], -path->pts[2 * i + 1]});
            if (auto c = contour(outline))
                (filled ? contours : outlines).push_back(std::move(*c));
        }
        extrude(contours, shape->fillRule == NSVG_FILLRULE_EVENODD, height, solids, skipped);
    }
    extrude(outlines, true, height, solids, skipped);
    if (solids.IsEmpty())
        throw GeometryError("No filled or closed shapes were found in this drawing. "
                            "Convert text and strokes to paths first.");

    if (skipped)
        note += std::to_string(skipped) + " self-crossing outline(s) were left out. ";
    if (lines)
        note += std::to_string(lines) + " open line(s) have no area and were left out. ";
    if (hasText)
        note += "Text is not imported; convert it to paths first. ";
    return joined(solids);
}

std::string extension(const std::filesystem::path& path)
{
    std::string e = path.extension().string();
    for (char& c : e)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

} // namespace

std::shared_ptr<const ImportedModel> makeExtrudedModel(
    const std::vector<std::vector<Outline>>& groups, double thickness, bool evenOdd)
{
    try {
        TopTools_ListOfShape solids;
        int skipped = 0;
        for (const auto& group : groups) {
            std::vector<Contour> contours;
            for (const Outline& outline : group)
                if (auto c = contour(outline))
                    contours.push_back(std::move(*c));
            extrude(contours, evenOdd, thickness, solids, skipped);
        }
        // Dropping part of a word silently would be worse than refusing it.
        if (skipped)
            throw GeometryError("Some of these outlines cross themselves.");
        if (solids.IsEmpty())
            throw GeometryError("There is nothing to draw.");
        return joined(solids);
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not build these outlines.");
    }
}

std::shared_ptr<const ImportedModel> makeRevolvedModel(const std::vector<Outline>& outlines,
                                                       double degrees)
{
    if (!std::isfinite(degrees) || degrees < 1 || degrees > 360)
        throw GeometryError("The spin angle must be between 1 and 360 degrees.");
    try {
        std::vector<Contour> contours;
        for (const Outline& outline : outlines) {
            for (const auto& p : outline)
                if (p[0] < -1e-6)
                    throw GeometryError("Keep the drawing to the right of the spin line.");
            if (auto c = contour(outline))
                contours.push_back(std::move(*c));
        }
        TopTools_ListOfShape faces, solids;
        int skipped = 0;
        extrude(contours, true, 0, faces, skipped); // a height of 0 leaves faces
        if (skipped)
            throw GeometryError("Some of these outlines cross themselves.");
        if (faces.IsEmpty())
            throw GeometryError("There is nothing to draw.");
        // Stand the drawing up, so its height is the scene's Z.
        gp_Trsf stand;
        stand.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)), kPi / 2);
        for (const TopoDS_Shape& face : faces) {
            const TopoDS_Shape upright = BRepBuilderAPI_Transform(face, stand, true).Shape();
            const gp_Ax1 axis(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1));
            TopoDS_Shape solid =
                degrees >= 360 - 1e-9
                    ? BRepPrimAPI_MakeRevol(upright, axis).Shape()
                    : BRepPrimAPI_MakeRevol(upright, axis, degrees * kPi / 180).Shape();
            if (volume(solid) < 1e-6 || !isValidSolid(solid))
                throw GeometryError("That drawing does not spin into a solid.");
            solids.Append(solid);
        }
        return joined(solids);
    } catch (const Standard_Failure&) {
        throw GeometryError("That drawing does not spin into a solid.");
    }
}

bool importNeedsUnits(const std::filesystem::path& path)
{
    return extension(path) == ".stl" || extension(path) == ".obj";
}

namespace {

Node importedNode(const std::string& name, std::shared_ptr<const ImportedModel> model)
{
    Node n;
    n.kind = ShapeKind::Imported;
    n.name = name;
    n.size = model->size;
    n.position = {0, 0, model->size.z / 2};
    n.color = {0.55f, 0.62f, 0.72f};
    n.model = std::move(model);
    return n;
}

// Every object on a 3MF build plate, keeping their arrangement, centred on the
// origin and resting on the ground.
ImportResult import3mf(const std::string& data, const std::string& name)
{
    std::vector<Node> nodes;
    Bounds all;
    int broken = 0;
    for (MeshData& mesh : read3mf(data)) {
        // makeMeshModel centres the mesh, so note where it was first.
        Bounds b;
        for (std::uint32_t i : mesh.triangles)
            b.add(Vec3{mesh.vertices[3 * i], mesh.vertices[3 * i + 1], mesh.vertices[3 * i + 2]});
        auto model = makeMeshModel(std::move(mesh.vertices), std::move(mesh.triangles));
        broken += !model->watertight;
        Node n = importedNode(mesh.name.empty() ? name : mesh.name, std::move(model));
        n.position = (b.min + b.max) * 0.5;
        all.add(b.min);
        all.add(b.max);
        nodes.push_back(std::move(n));
    }
    const Vec3 origin{all.center().x, all.center().y, all.min.z};
    for (Node& n : nodes)
        n.position = n.position - origin;
    ImportResult result;
    result.node = nodes.front();
    result.others.assign(nodes.begin() + 1, nodes.end());
    if (broken)
        result.note = "Some meshes have gaps and cannot be combined with holes. ";
    return result;
}

} // namespace

ImportResult importFile(const std::filesystem::path& path, const ImportOptions& options)
{
    const std::string type = extension(path);
    ImportResult result;
    std::shared_ptr<const ImportedModel> model;
    try {
        if (type == ".stl" || type == ".obj") {
            MeshBuilder mesh;
            const std::string data = readFile(path);
            if (type == ".stl")
                readStl(data, options.unitMm, mesh);
            else
                readObj(data, options.unitMm, mesh);
            if (mesh.triangles.empty())
                throw GeometryError("The file contains no triangles.");
            model = makeMeshModel(std::move(mesh.vertices), std::move(mesh.triangles));
            if (!model->watertight)
                result.note = "This mesh has gaps: you can move, resize and export it, but not "
                              "combine it with holes. ";
            else if (model->triangles.size() / 3 > kMaxBooleanTriangles)
                result.note = "This mesh is very detailed: you can move, resize and export it, "
                              "but not combine it with holes. ";
        } else if (type == ".3mf") {
            const auto stem = path.stem().u8string();
            return import3mf(readFile(path), {stem.begin(), stem.end()});
        } else if (type == ".step" || type == ".stp") {
            model = readStep(path);
        } else if (type == ".svg") {
            model = readSvg(readFile(path), options.svgThickness, result.note);
        } else {
            throw GeometryError("TinkerFab can import STL, OBJ, 3MF, STEP and SVG files.");
        }
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not read this file.");
    }

    const auto stem = path.stem().u8string();
    result.node = importedNode({stem.begin(), stem.end()}, std::move(model));
    return result;
}

} // namespace tf
