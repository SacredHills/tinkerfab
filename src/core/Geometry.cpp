#include "core/Geometry.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Writer.hxx>
#include <ShapeFix_Solid.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <gp_Pln.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_GTrsf.hxx>

#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_PrinterOStream.hxx>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>
#include <sstream>

namespace tf {

struct GeometryCache {
    std::string key;
    TopoDS_Shape shape;
    Bounds bounds;
    std::optional<Mesh> mesh;
    // Last world extents computed the slow way, relative to the position.
    std::optional<std::pair<Mat3, Bounds>> rotated;
};

namespace {

constexpr double kMinSize = 0.01;

// Everything that changes the local geometry (not the node's own transform).
void writeKey(const Node& n, std::ostream& os)
{
    os << static_cast<int>(n.kind) << ':';
    if (n.isGroup()) {
        os << static_cast<int>(n.op) << '{';
        for (const auto& c : n.children) {
            writeKey(*c, os);
            for (const Vec3* v : {&c->position, &c->rotation, &c->scale})
                os << v->x << ',' << v->y << ',' << v->z << ';';
            os << c->hole << '|';
        }
        os << '}';
    } else if (n.kind == ShapeKind::Imported) {
        os << n.size.x << ',' << n.size.y << ',' << n.size.z << ','
           << (n.model ? n.model->serial : 0);
    } else {
        os << n.size.x << ',' << n.size.y << ',' << n.size.z << ',' << n.cornerRadius << ','
           << n.sides << ',' << n.wall;
    }
}

std::uint64_t nextMeshSerial()
{
    static std::atomic<std::uint64_t> serial{0};
    return ++serial;
}

TopoDS_Shape stretched(const TopoDS_Shape& s, const Vec3& f)
{
    Affine a;
    a.linear = scaleMatrix(f);
    return applyAffine(s, a);
}

// Extrude a planar polygon by `vector`.
TopoDS_Shape prism(const std::vector<gp_Pnt>& points, const gp_Vec& vector)
{
    BRepBuilderAPI_MakePolygon polygon;
    for (const auto& p : points)
        polygon.Add(p);
    polygon.Close();
    BRepBuilderAPI_MakeFace face(polygon.Wire(), true);
    return BRepPrimAPI_MakePrism(face.Face(), vector).Shape();
}

// Regular polygon outline stretched to exactly fill width x depth.
std::vector<gp_Pnt> regularOutline(int sides, double w, double d, double z)
{
    std::vector<std::pair<double, double>> unit;
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    // Start so that one flat side faces the front (-Y).
    const double start = -kPi / 2 + kPi / sides;
    for (int i = 0; i < sides; ++i) {
        const double a = start + 2 * kPi * i / sides;
        const double x = std::cos(a), y = std::sin(a);
        unit.emplace_back(x, y);
        minX = std::min(minX, x), maxX = std::max(maxX, x);
        minY = std::min(minY, y), maxY = std::max(maxY, y);
    }
    std::vector<gp_Pnt> out;
    for (auto [x, y] : unit)
        out.emplace_back((x - (minX + maxX) / 2) * w / (maxX - minX),
                         (y - (minY + maxY) / 2) * d / (maxY - minY), z);
    return out;
}

TopoDS_Shape pyramid(int sides, double w, double d, double h)
{
    const auto base = regularOutline(sides, w, d, -h / 2);
    const gp_Pnt apex(0, 0, h / 2);
    auto face = [](const std::vector<gp_Pnt>& pts) {
        BRepBuilderAPI_MakePolygon polygon;
        for (const auto& p : pts)
            polygon.Add(p);
        polygon.Close();
        return BRepBuilderAPI_MakeFace(polygon.Wire(), true).Face();
    };
    // Faces are built separately, sewn into a closed shell, then made a solid.
    BRepBuilderAPI_Sewing sewing;
    sewing.Add(face({base.rbegin(), base.rend()}));
    for (size_t i = 0; i < base.size(); ++i)
        sewing.Add(face({base[i], base[(i + 1) % base.size()], apex}));
    sewing.Perform();
    TopExp_Explorer shell(sewing.SewedShape(), TopAbs_SHELL);
    if (!shell.More())
        throw GeometryError("The pyramid could not be built.");
    ShapeFix_Solid fix;
    return fix.SolidFromShell(TopoDS::Shell(shell.Current()));
}

TopoDS_Shape roundEdges(const TopoDS_Shape& box, double radius)
{
    BRepFilletAPI_MakeFillet fillet(box);
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(box, TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i)
        fillet.Add(radius, TopoDS::Edge(edges(i)));
    fillet.Build();
    if (!fillet.IsDone())
        throw GeometryError("That corner radius is too large for this shape.");
    return fillet.Shape();
}

TopoDS_Shape buildPrimitive(const Node& n)
{
    const double w = n.size.x, d = n.size.y, h = n.size.z;
    for (double v : {w, d, h})
        if (!std::isfinite(v) || v < kMinSize || v > 1e5)
            throw GeometryError("Sizes must be between 0.01 mm and 100 000 mm.");
    const double r = w / 2;
    const bool round = std::abs(w - d) < 1e-9;
    const gp_Ax2 base(gp_Pnt(0, 0, -h / 2), gp_Dir(0, 0, 1));

    switch (n.kind) {
    case ShapeKind::Box: {
        TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(-w / 2, -d / 2, -h / 2), w, d, h).Shape();
        const double radius = std::min(n.cornerRadius, std::min({w, d, h}) * 0.49);
        return radius > 1e-6 ? roundEdges(box, radius) : box;
    }
    case ShapeKind::Sphere: {
        const TopoDS_Shape s = BRepPrimAPI_MakeSphere(r).Shape();
        return round && std::abs(w - h) < 1e-9 ? s : stretched(s, {1, d / w, h / w});
    }
    case ShapeKind::Cylinder: {
        const TopoDS_Shape s = BRepPrimAPI_MakeCylinder(base, r, h).Shape();
        return round ? s : stretched(s, {1, d / w, 1});
    }
    case ShapeKind::Cone: {
        const TopoDS_Shape s = BRepPrimAPI_MakeCone(base, r, 0.0, h).Shape();
        return round ? s : stretched(s, {1, d / w, 1});
    }
    case ShapeKind::Torus: {
        const double minor = h / 2, major = w / 2 - minor;
        if (round && major > minor)
            return BRepPrimAPI_MakeTorus(major, minor).Shape();
        // Proportions that cannot be a true torus are a stretched one.
        const TopoDS_Shape unit = BRepPrimAPI_MakeTorus(0.35, 0.15).Shape();
        return stretched(unit, {w, d, h / 0.3});
    }
    case ShapeKind::Wedge:
        return prism({{-w / 2, -d / 2, -h / 2}, {w / 2, -d / 2, -h / 2}, {-w / 2, -d / 2, h / 2}},
                     gp_Vec(0, d, 0));
    case ShapeKind::Roof:
        return prism({{-w / 2, -d / 2, -h / 2}, {w / 2, -d / 2, -h / 2}, {0, -d / 2, h / 2}},
                     gp_Vec(0, d, 0));
    case ShapeKind::Pyramid:
    case ShapeKind::Polygon: {
        if (n.sides < 3 || n.sides > 64)
            throw GeometryError("The number of sides must be between 3 and 64.");
        if (n.kind == ShapeKind::Polygon)
            return prism(regularOutline(n.sides, w, d, -h / 2), gp_Vec(0, 0, h));
        return pyramid(n.sides, w, d, h);
    }
    case ShapeKind::Tube: {
        if (n.wall < kMinSize || n.wall >= std::min(w, d) / 2)
            throw GeometryError("The wall must be thinner than half the tube's width.");
        // An annular face extruded upwards: exact, and much faster than cutting
        // one cylinder out of another.
        auto ring = [&](double a, double b) {
            const gp_Dir major = a >= b ? gp_Dir(1, 0, 0) : gp_Dir(0, 1, 0);
            const gp_Ax2 axis(gp_Pnt(0, 0, -h / 2), gp_Dir(0, 0, 1), major);
            TopoDS_Edge edge;
            if (std::abs(a - b) < 1e-9)
                edge = BRepBuilderAPI_MakeEdge(gp_Circ(axis, a)).Edge();
            else
                edge = BRepBuilderAPI_MakeEdge(gp_Elips(axis, std::max(a, b), std::min(a, b)))
                           .Edge();
            return BRepBuilderAPI_MakeWire(edge).Wire();
        };
        BRepBuilderAPI_MakeFace face(ring(w / 2, d / 2), true);
        TopoDS_Wire inner = ring(w / 2 - n.wall, d / 2 - n.wall);
        inner.Reverse();
        face.Add(inner);
        return BRepPrimAPI_MakePrism(face.Face(), gp_Vec(0, 0, h)).Shape();
    }
    case ShapeKind::Group:
    case ShapeKind::Imported:
        break;
    }
    throw GeometryError("Unknown shape.");
}

template <class Operation>
TopoDS_Shape runBoolean(const TopoDS_Shape& object, const std::vector<TopoDS_Shape>& tools)
{
    Operation op;
    TopTools_ListOfShape arguments, toolList;
    arguments.Append(object);
    for (const auto& t : tools)
        toolList.Append(t);
    op.SetArguments(arguments);
    op.SetTools(toolList);
    op.SetRunParallel(true);
    op.SetUseOBB(true);
    op.Build();
    if (!op.IsDone() || op.HasErrors())
        throw GeometryError("These shapes could not be combined. Try moving them slightly.");
    return op.Shape();
}

// Size relative to the file's.
Vec3 importFactor(const Node& n)
{
    return {n.size.x / n.model->size.x, n.size.y / n.model->size.y, n.size.z / n.model->size.z};
}

// One planar face per triangle, sharing vertices and edges. Separate pieces
// become separate solids; inward-facing pieces are cavities.
TopoDS_Shape meshShape(const ImportedModel& m, const Vec3& f)
{
    BRep_Builder builder;
    const size_t vertexCount = m.vertices.size() / 3, count = m.triangles.size() / 3;
    std::vector<gp_Pnt> points;
    std::vector<TopoDS_Vertex> vertices;
    points.reserve(vertexCount);
    for (size_t i = 0; i < vertexCount; ++i) {
        points.emplace_back(m.vertices[3 * i] * f.x, m.vertices[3 * i + 1] * f.y,
                            m.vertices[3 * i + 2] * f.z);
        vertices.push_back(BRepBuilderAPI_MakeVertex(points.back()));
    }

    // Connected pieces (union-find over shared vertices).
    std::vector<std::uint32_t> parent(vertexCount);
    std::iota(parent.begin(), parent.end(), 0u);
    auto root = [&](std::uint32_t v) {
        while (parent[v] != v)
            v = parent[v] = parent[parent[v]];
        return v;
    };
    for (size_t t = 0; t < count; ++t)
        for (int k = 1; k < 3; ++k)
            parent[root(m.triangles[3 * t + k])] = root(m.triangles[3 * t]);

    struct Piece {
        TopoDS_Shell shell;
        double volume = 0; // signed
        Bounds bounds;
    };
    std::map<std::uint32_t, Piece> pieces;
    std::map<std::pair<std::uint32_t, std::uint32_t>, TopoDS_Edge> edges;
    for (size_t t = 0; t < count; ++t) {
        const std::uint32_t* v = &m.triangles[3 * t];
        const gp_Pnt &a = points[v[0]], &b = points[v[1]], &c = points[v[2]];
        const gp_Vec normal = gp_Vec(a, b).Crossed(gp_Vec(a, c));
        if (normal.Magnitude() < 1e-12)
            continue;
        TopoDS_Wire wire;
        builder.MakeWire(wire);
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t from = v[k], to = v[(k + 1) % 3];
            const auto key = std::minmax(from, to);
            auto it = edges.find(key);
            if (it == edges.end())
                it = edges.emplace(key, BRepBuilderAPI_MakeEdge(vertices[key.first],
                                                                vertices[key.second]))
                         .first;
            builder.Add(wire, from < to ? it->second : TopoDS::Edge(it->second.Reversed()));
        }
        wire.Closed(true);
        Piece& piece = pieces[root(v[0])];
        if (piece.shell.IsNull())
            builder.MakeShell(piece.shell);
        builder.Add(piece.shell,
                    BRepBuilderAPI_MakeFace(gp_Pln(a, gp_Dir(normal)), wire, true).Face());
        piece.volume += a.XYZ().Dot(b.XYZ().Crossed(c.XYZ())) / 6;
        for (const gp_Pnt* p : {&a, &b, &c})
            piece.bounds.add(Vec3{p->X(), p->Y(), p->Z()});
    }
    if (pieces.empty())
        throw GeometryError("The mesh has no usable triangles.");

    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    if (!m.watertight) {
        for (auto& [key, piece] : pieces)
            builder.Add(compound, piece.shell);
        return compound;
    }
    // A file whose triangles all face inwards is simply inside out.
    if (std::all_of(pieces.begin(), pieces.end(),
                    [](const auto& p) { return p.second.volume < 0; }))
        for (auto& [key, piece] : pieces) {
            piece.shell.Reverse();
            piece.volume = -piece.volume;
        }
    std::vector<std::pair<const Piece*, TopoDS_Solid>> solids;
    for (auto& [key, piece] : pieces) {
        if (piece.volume < 0)
            continue;
        piece.shell.Closed(true);
        TopoDS_Solid solid;
        builder.MakeSolid(solid);
        builder.Add(solid, piece.shell);
        solids.emplace_back(&piece, solid);
    }
    for (auto& [key, cavity] : pieces) {
        if (cavity.volume >= 0)
            continue;
        std::pair<const Piece*, TopoDS_Solid>* owner = nullptr;
        for (auto& s : solids) {
            bool contains = true;
            for (int i = 0; i < 3; ++i)
                contains &= s.first->bounds.min[i] <= cavity.bounds.min[i] &&
                            s.first->bounds.max[i] >= cavity.bounds.max[i];
            if (contains && (!owner || s.first->volume < owner->first->volume))
                owner = &s;
        }
        if (owner) {
            cavity.shell.Closed(true);
            builder.Add(owner->second, cavity.shell);
        }
    }
    for (auto& s : solids)
        builder.Add(compound, s.second);
    return compound;
}

TopoDS_Shape buildImported(const Node& n)
{
    const Vec3 f = importFactor(n);
    if (n.model->isMesh())
        return meshShape(*n.model, f);
    const bool original = length(f - Vec3{1, 1, 1}) < 1e-9;
    // Always a copy: booleans may run on another thread and adjust tolerances.
    return original ? BRepBuilderAPI_Copy(n.model->brep).Shape() : stretched(n.model->brep, f);
}

// Imported meshes that cannot take part in booleans, with the reason.
void checkCombinable(const Node& n)
{
    if (n.kind != ShapeKind::Imported || !n.model->isMesh())
        return;
    if (!n.model->watertight)
        throw GeometryError("\"" + n.name + "\" is a mesh with gaps, so it cannot be welded or "
                            "cut. \"Group, keep colors\" still works without holes.");
    if (n.model->triangles.size() / 3 > kMaxBooleanTriangles)
        throw GeometryError("\"" + n.name + "\" has too many triangles to weld or cut (limit "
                            "50,000). \"Group, keep colors\" still works without holes.");
}

TopoDS_Shape buildGroup(const Node& n)
{
    if (n.children.empty())
        throw GeometryError("A group needs at least one object.");
    std::vector<TopoDS_Shape> solids, holes;
    // A member that keeps its parts is welded part by part.
    for (const auto& c : n.children) {
        if (c->keepsParts() && n.op == GroupOp::Intersect)
            throw GeometryError("Ungroup \"" + c->name + "\" first.");
        forEachPart(*c, [](const Node& part, const Affine&, bool) { checkCombinable(part); });
    }
    for (const auto& c : n.children)
        forEachPart(*c, [&](const Node& part, const Affine& outer, bool hole) {
            (hole && n.op == GroupOp::Combine ? holes : solids)
                .push_back(applyAffine(worldShape(part), outer));
        });
    if (solids.empty()) // a group made only of holes acts as one bigger hole
        solids.swap(holes);

    TopoDS_Shape result = solids.front();
    if (n.op == GroupOp::Intersect) {
        for (size_t i = 1; i < solids.size(); ++i)
            result = runBoolean<BRepAlgoAPI_Common>(result, {solids[i]});
    } else {
        if (solids.size() > 1)
            result = runBoolean<BRepAlgoAPI_Fuse>(result, {solids.begin() + 1, solids.end()});
        if (!holes.empty())
            result = runBoolean<BRepAlgoAPI_Cut>(result, holes);
    }
    if (volume(result) < 1e-6)
        throw GeometryError(n.op == GroupOp::Intersect
                                ? "These shapes do not overlap, so nothing would be left."
                                : "The holes would remove everything, so nothing would be left.");
    ShapeUpgrade_UnifySameDomain unify(result);
    unify.Build();
    // Checking is the slowest step for faceted shapes, so check only once.
    if (isValidSolid(unify.Shape()))
        result = unify.Shape();
    else if (!isValidSolid(result))
        throw GeometryError("Combining these shapes produced a broken solid, so it was cancelled.");
    return result;
}

} // namespace

const Mesh& localMesh(const Node& node); // defined below

namespace {

// The parts' display meshes in one, for picking, measuring and handles.
Mesh partsMesh(const Node& group)
{
    Mesh out;
    out.serial = nextMeshSerial();
    for (const auto& child : group.children) {
        const Mesh& part = localMesh(*child);
        const Affine place = child->transform();
        const Mat3 inverse = place.linear.inverse();
        for (size_t i = 0; i < part.positions.size(); i += 3) {
            const Vec3 p = place.apply(
                {part.positions[i], part.positions[i + 1], part.positions[i + 2]});
            const Vec3 q{part.normals[i], part.normals[i + 1], part.normals[i + 2]};
            const Vec3 normal = normalized(
                {dot(inverse.column(0), q), dot(inverse.column(1), q), dot(inverse.column(2), q)});
            for (int k = 0; k < 3; ++k) {
                out.positions.push_back(float(p[k]));
                out.normals.push_back(float(normal[k]));
            }
            out.bounds.add(p);
        }
        for (size_t i = 0; i < part.edges.size(); i += 3) {
            const Vec3 p = place.apply({part.edges[i], part.edges[i + 1], part.edges[i + 2]});
            for (int k = 0; k < 3; ++k)
                out.edges.push_back(float(p[k]));
        }
    }
    return out;
}

GeometryCache& cacheFor(const Node& n)
{
    std::ostringstream os;
    os.precision(17);
    writeKey(n, os);
    if (n.cache && n.cache->key == os.str())
        return *n.cache;

    auto cache = std::make_shared<GeometryCache>();
    cache->key = os.str();
    if (n.kind == ShapeKind::Imported) { // the B-Rep is only built when asked for
        if (!n.model)
            throw GeometryError("The imported shape is missing its data.");
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(n.size[i]) || n.size[i] < kMinSize || n.size[i] > 1e5)
                throw GeometryError("Sizes must be between 0.01 mm and 100 000 mm.");
        cache->bounds.add(n.size * -0.5);
        cache->bounds.add(n.size * 0.5);
        n.cache = cache;
        return *n.cache;
    }
    if (n.keepsParts()) { // no kernel work; the B-Rep is only built when asked for
        if (n.children.empty())
            throw GeometryError("A group needs at least one object.");
        cache->mesh = partsMesh(n);
        cache->bounds = cache->mesh->bounds;
        n.cache = cache;
        return *n.cache;
    }
    try {
        cache->shape = n.isGroup() ? buildGroup(n) : buildPrimitive(n);
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not build this shape.");
    }
    if (cache->shape.IsNull())
        throw GeometryError("The geometry kernel could not build this shape.");
    if (n.isGroup()) {
        cache->bounds = exactBounds(cache->shape);
    } else { // primitives fill their size by construction (see the tests)
        cache->bounds.add(n.size * -0.5);
        cache->bounds.add(n.size * 0.5);
    }
    n.cache = cache; // only replaced after a successful build
    return *n.cache;
}

Mesh tessellate(const TopoDS_Shape& source, const Bounds& bounds)
{
    // Mesh a copy so the cached B-Rep never carries triangulation state.
    const TopoDS_Shape shape = BRepBuilderAPI_Copy(source).Shape();
    const double deflection = std::clamp(length(bounds.size()) * 0.001, 0.005, 0.5);
    BRepMesh_IncrementalMesh mesher(shape, deflection, false, 0.25, false);

    Mesh mesh;
    mesh.serial = nextMeshSerial();
    auto push = [](std::vector<float>& v, const gp_XYZ& p) {
        v.insert(v.end(), {float(p.X()), float(p.Y()), float(p.Z())});
    };
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        TopLoc_Location location;
        const Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, location);
        if (tri.IsNull())
            continue;
        if (!tri->HasNormals())
            tri->ComputeNormals();
        const gp_Trsf& trsf = location.Transformation();
        const bool reversed = face.Orientation() == TopAbs_REVERSED;
        for (int i = 1; i <= tri->NbTriangles(); ++i) {
            int index[3];
            tri->Triangle(i).Get(index[0], index[1], index[2]);
            if (reversed)
                std::swap(index[1], index[2]);
            gp_XYZ p[3];
            for (int k = 0; k < 3; ++k)
                p[k] = tri->Node(index[k]).Transformed(trsf).XYZ();
            gp_XYZ flat = (p[1] - p[0]).Crossed(p[2] - p[0]);
            if (flat.Modulus() > 1e-12)
                flat.Normalize();
            for (int k = 0; k < 3; ++k) {
                gp_Dir normal = tri->Normal(index[k]).Transformed(trsf);
                if (reversed)
                    normal.Reverse();
                push(mesh.positions, p[k]);
                // Cone tips and sphere poles can carry degenerate normals.
                push(mesh.normals, normal.XYZ().Dot(flat) > 0.3 ? normal.XYZ() : flat);
                mesh.bounds.add(Vec3{p[k].X(), p[k].Y(), p[k].Z()});
            }
        }
    }

    TopTools_IndexedDataMapOfShapeListOfShape faces;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, faces);
    TopTools_IndexedMapOfShape allFaces;
    TopExp::MapShapes(shape, TopAbs_FACE, allFaces);
    const bool faceted = allFaces.Extent() > 100;
    auto planeNormal = [](const TopoDS_Shape& f) -> std::optional<gp_Dir> {
        const BRepAdaptor_Surface surface(TopoDS::Face(f));
        if (surface.GetType() != GeomAbs_Plane)
            return std::nullopt;
        gp_Dir d = surface.Plane().Axis().Direction();
        if (f.Orientation() == TopAbs_REVERSED)
            d.Reverse();
        return d;
    };

    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
        if (faceted && faces.Contains(edge) && faces.FindFromKey(edge).Extent() == 2) {
            const auto a = planeNormal(faces.FindFromKey(edge).First());
            const auto b = planeNormal(faces.FindFromKey(edge).Last());
            if (a && b && std::abs(a->Dot(*b)) > 0.87)
                continue;
        }
        if (BRep_Tool::Degenerated(edge))
            continue;
        const BRepAdaptor_Curve curve(edge);
        GCPnts_TangentialDeflection points(curve, 0.2, deflection);
        for (int k = 1; k < points.NbPoints(); ++k) {
            push(mesh.edges, points.Value(k).XYZ());
            push(mesh.edges, points.Value(k + 1).XYZ());
        }
    }
    return mesh;
}

// Shapes whose display mesh for any size is a stretched copy of one mesh.
bool scalable(const Node& n)
{
    switch (n.kind) {
    case ShapeKind::Box: return n.cornerRadius <= 1e-6;
    case ShapeKind::Torus:
    case ShapeKind::Tube:
    case ShapeKind::Group:
    case ShapeKind::Imported: return false;
    default: return true;
    }
}

Mesh stretchedCopy(const Mesh& source, const Vec3& f)
{
    Mesh mesh = source;
    mesh.serial = nextMeshSerial();
    for (size_t i = 0; i < mesh.positions.size(); i += 3) {
        const Vec3 normal = normalized(
            {mesh.normals[i] / f.x, mesh.normals[i + 1] / f.y, mesh.normals[i + 2] / f.z});
        for (int k = 0; k < 3; ++k) {
            mesh.positions[i + k] *= float(f[k]);
            mesh.normals[i + k] = float(normal[k]);
        }
    }
    for (size_t i = 0; i < mesh.edges.size(); ++i)
        mesh.edges[i] *= float(f[int(i % 3)]);
    for (int k = 0; k < 3; ++k) {
        mesh.bounds.min[k] *= f[k];
        mesh.bounds.max[k] *= f[k];
    }
    return mesh;
}

Mesh stretchedUnitMesh(const Node& n)
{
    constexpr double kUnit = 20;
    static std::map<std::pair<ShapeKind, int>, Mesh> units;
    static std::mutex guard; // shapes are also built on background threads
    const std::lock_guard lock(guard);
    const bool polygonal = n.kind == ShapeKind::Polygon || n.kind == ShapeKind::Pyramid;
    const auto key = std::make_pair(n.kind, polygonal ? n.sides : 0);
    auto it = units.find(key);
    if (it == units.end()) {
        Node unit = n;
        unit.size = {kUnit, kUnit, kUnit};
        unit.cornerRadius = 0;
        unit.cache.reset();
        const GeometryCache& c = cacheFor(unit);
        it = units.emplace(key, tessellate(c.shape, c.bounds)).first;
    }

    return stretchedCopy(it->second, n.size * (1 / kUnit));
}

bool allFacesPlanar(const TopoDS_Shape& shape)
{
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next())
        if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() != GeomAbs_Plane)
            return false;
    return true;
}

TopoDS_Compound exportCompound(const std::vector<NodePtr>& nodes)
{
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    int count = 0;
    for (const auto& n : nodes) {
        if (!n->visible || n->hole)
            continue;
        forEachPart(*n, [&](const Node& part, const Affine& outer, bool hole) {
            if (hole)
                return;
            builder.Add(compound, applyAffine(worldShape(part), outer));
            ++count;
        });
    }
    if (count == 0)
        throw GeometryError("There is nothing to export. Holes and hidden objects are skipped.");
    return compound;
}

std::string utf8(const std::filesystem::path& p)
{
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

} // namespace

const TopoDS_Shape& localShape(const Node& node)
{
    GeometryCache& c = cacheFor(node);
    if (c.shape.IsNull() && (node.kind == ShapeKind::Imported || node.keepsParts())) {
        try {
            if (node.keepsParts()) {
                BRep_Builder builder;
                TopoDS_Compound compound;
                builder.MakeCompound(compound);
                for (const auto& child : node.children)
                    builder.Add(compound, worldShape(*child));
                c.shape = compound;
            } else {
                c.shape = buildImported(node);
            }
        } catch (const Standard_Failure&) {
            throw GeometryError("The geometry kernel could not build this shape.");
        }
    }
    return c.shape;
}

std::optional<std::pair<Node, Node>> splitNode(const Node& node, int axis, double at)
{
    const Bounds bounds = worldBounds(node);
    if (at <= bounds.min[axis] + kMinSize || at >= bounds.max[axis] - kMinSize)
        return std::nullopt;
    if (node.keepsParts())
        throw GeometryError("Ungroup \"" + node.name + "\" before cutting it.");
    checkCombinable(node);
    try {
        const TopoDS_Shape whole = worldShape(node);
        auto half = [&](bool upper) {
            Vec3 lo = bounds.min - Vec3{1, 1, 1}, hi = bounds.max + Vec3{1, 1, 1};
            (upper ? lo : hi)[axis] = at;
            const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(lo.x, lo.y, lo.z),
                                                         gp_Pnt(hi.x, hi.y, hi.z))
                                         .Shape();
            return runBoolean<BRepAlgoAPI_Common>(whole, {box});
        };
        std::pair<Node, Node> out;
        int part = 0;
        for (Node* piece : {&out.first, &out.second}) {
            TopoDS_Shape shape = half(part == 1);
            if (volume(shape) < 1e-6)
                return std::nullopt;
            ShapeUpgrade_UnifySameDomain unify(shape);
            unify.Build();
            if (isValidSolid(unify.Shape()))
                shape = unify.Shape();
            else if (!isValidSolid(shape))
                throw GeometryError("Cutting there produced a broken solid. Move the cut a little.");
            piece->kind = ShapeKind::Imported;
            piece->name = node.name + (part == 0 ? " (1)" : " (2)");
            piece->model = makeBrepModel(shape);
            piece->size = piece->model->size;
            piece->position = exactBounds(shape).center();
            piece->color = node.color;
            piece->transparency = node.transparency;
            piece->hole = node.hole;
            ++part;
        }
        return out;
    } catch (const Standard_Failure&) {
        throw GeometryError("The geometry kernel could not cut this shape.");
    }
}

void centreGroup(Node& group)
{
    const GeometryCache& built = cacheFor(group);
    const Vec3 centre = built.bounds.center();
    if (group.keepsParts()) {
        for (auto& child : group.children) {
            auto moved = std::make_shared<Node>(*child);
            moved->position = moved->position - centre;
            child = moved;
        }
        group.position = centre;
        group.cache.reset();
        cacheFor(group);
        return;
    }
    auto cache = std::make_shared<GeometryCache>();
    gp_Trsf move;
    move.SetTranslation(gp_Vec(-centre.x, -centre.y, -centre.z));
    cache->shape = built.shape.Moved(TopLoc_Location(move));
    cache->bounds.add(built.bounds.min - centre);
    cache->bounds.add(built.bounds.max - centre);
    for (auto& child : group.children) {
        auto moved = std::make_shared<Node>(*child);
        moved->position = moved->position - centre;
        child = moved;
    }
    group.position = centre;
    std::ostringstream key;
    key.precision(17);
    writeKey(group, key);
    cache->key = key.str();
    group.cache = cache;
}

void validate(const Node& node)
{
    cacheFor(node);
}

std::shared_ptr<const ImportedModel> makeMeshModel(std::vector<float> vertices,
                                                   std::vector<std::uint32_t> triangles,
                                                   bool smooth)
{
    auto m = std::make_shared<ImportedModel>();
    const size_t vertexCount = vertices.size() / 3;
    if (vertices.size() % 3 || triangles.size() % 3 || triangles.empty() ||
        triangles.size() / 3 > 1'000'000)
        throw GeometryError("The mesh data is damaged.");
    Bounds bounds;
    for (std::uint32_t i : triangles) {
        if (i >= vertexCount)
            throw GeometryError("The mesh data is damaged.");
        bounds.add(Vec3{vertices[3 * i], vertices[3 * i + 1], vertices[3 * i + 2]});
    }
    m->size = bounds.size();
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(m->size[k]) || m->size[k] < kMinSize || m->size[k] > 1e5)
            throw GeometryError("The model is flat or its size is out of range. "
                                "Try a different unit.");
    const Vec3 centre = (bounds.min + bounds.max) * 0.5;
    for (size_t i = 0; i < vertices.size(); ++i)
        vertices[i] = float(vertices[i] - centre[int(i % 3)]);

    // Watertight: every edge is walked once in each direction.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<int, int>> uses;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Vec3>> normals;
    Mesh& mesh = m->display;
    mesh.serial = nextMeshSerial();
    auto point = [&](std::uint32_t i) {
        return Vec3{vertices[3 * i], vertices[3 * i + 1], vertices[3 * i + 2]};
    };
    for (size_t t = 0; t < triangles.size(); t += 3) {
        const Vec3 a = point(triangles[t]), b = point(triangles[t + 1]),
                   c = point(triangles[t + 2]);
        const Vec3 normal = normalized(cross(b - a, c - a));
        for (int k = 0; k < 3; ++k) {
            const Vec3 p = point(triangles[t + k]);
            for (int d = 0; d < 3; ++d) {
                mesh.positions.push_back(float(p[d]));
                mesh.normals.push_back(float(normal[d]));
            }
            mesh.bounds.add(p);
            const std::uint32_t from = triangles[t + k], to = triangles[t + (k + 1) % 3];
            const auto key = std::minmax(from, to);
            auto& use = uses[key];
            ++(from < to ? use.first : use.second);
            if (!smooth)
                normals[key].push_back(normal);
        }
    }
    m->watertight = std::all_of(uses.begin(), uses.end(), [](const auto& u) {
        return u.second.first == 1 && u.second.second == 1;
    });
    for (const auto& [key, n] : normals)
        if (n.size() != 2 || dot(n[0], n[1]) < 0.87) // outline sharp edges only
            for (std::uint32_t i : {key.first, key.second})
                for (int d = 0; d < 3; ++d)
                    mesh.edges.push_back(vertices[3 * i + d]);

    if (smooth) { // one blended normal per shared corner
        std::vector<Vec3> sum(vertexCount);
        for (size_t t = 0; t < triangles.size(); t += 3) {
            const Vec3 a = point(triangles[t]);
            const Vec3 n = cross(point(triangles[t + 1]) - a, point(triangles[t + 2]) - a);
            for (int k = 0; k < 3; ++k)
                sum[triangles[t + k]] = sum[triangles[t + k]] + n;
        }
        for (size_t c = 0; c < triangles.size(); ++c) {
            const Vec3 n = normalized(sum[triangles[c]]);
            for (int d = 0; d < 3; ++d)
                mesh.normals[3 * c + d] = float(n[d]);
        }
    }

    m->vertices = std::move(vertices);
    m->triangles = std::move(triangles);
    m->serial = nextMeshSerial();
    return m;
}

std::shared_ptr<const ImportedModel> makeBrepModel(const TopoDS_Shape& shape)
{
    const Bounds bounds = exactBounds(shape);
    auto m = std::make_shared<ImportedModel>();
    m->size = bounds.size();
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(m->size[k]) || m->size[k] < kMinSize || m->size[k] > 1e5)
            throw GeometryError("The model is flat or its size is out of range.");
    Affine centre;
    centre.translation = (bounds.min + bounds.max) * -0.5;
    m->brep = applyAffine(shape, centre);
    Bounds centred;
    centred.add(m->size * -0.5);
    centred.add(m->size * 0.5);
    m->display = tessellate(m->brep, centred);
    if (m->display.positions.empty())
        throw GeometryError("The shape has no visible surface.");
    m->serial = nextMeshSerial();
    return m;
}

const Mesh& localMesh(const Node& node)
{
    GeometryCache& c = cacheFor(node);
    if (!c.mesh) {
        if (node.kind == ShapeKind::Imported)
            c.mesh = stretchedCopy(node.model->display, importFactor(node));
        else
            c.mesh = scalable(node) ? stretchedUnitMesh(node) : tessellate(c.shape, c.bounds);
    }
    return *c.mesh;
}

TopoDS_Shape applyAffine(const TopoDS_Shape& shape, const Affine& a)
{
    const Vec3 x = a.linear.column(0), y = a.linear.column(1), z = a.linear.column(2);
    const double s = length(x);
    const bool similarity = std::abs(length(y) - s) < 1e-9 && std::abs(length(z) - s) < 1e-9 &&
                            std::abs(dot(x, y)) < 1e-9 && std::abs(dot(x, z)) < 1e-9 &&
                            std::abs(dot(y, z)) < 1e-9;
    const auto& m = a.linear.m;
    const Vec3& t = a.translation;
    if (similarity) { // rotation, uniform scale, mirror: keeps analytic surfaces
        gp_Trsf trsf;
        trsf.SetValues(m[0][0], m[0][1], m[0][2], t.x, m[1][0], m[1][1], m[1][2], t.y,
                       m[2][0], m[2][1], m[2][2], t.z);
        return BRepBuilderAPI_Transform(shape, trsf, true).Shape();
    }
    gp_GTrsf g;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            g.SetValue(i + 1, j + 1, m[i][j]);
        g.SetValue(i + 1, 4, t[i]);
    }
    return BRepBuilderAPI_GTransform(shape, g, true).Shape();
}

TopoDS_Shape worldShape(const Node& node)
{
    return applyAffine(localShape(node), node.transform());
}

namespace {
// OCCT's bounds optimiser can stop short of the true extreme on free-form
// surfaces (seen with a stretched sphere on Apple Silicon). Points of a fine
// tessellation lie on the surface, so adding them can only correct that.
void addSurfaceSamples(const TopoDS_Shape& shape, Bounds& bounds)
{
    bool freeForm = false;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More() && !freeForm; ex.Next()) {
        const auto type = BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType();
        freeForm = type == GeomAbs_BSplineSurface || type == GeomAbs_BezierSurface;
    }
    if (!freeForm)
        return;
    const TopoDS_Shape copy = BRepBuilderAPI_Copy(shape).Shape();
    const double deflection = std::max(length(bounds.size()) * 2e-4, 1e-3);
    BRepMesh_IncrementalMesh mesher(copy, deflection, false, 0.1, false);
    for (TopExp_Explorer ex(copy, TopAbs_FACE); ex.More(); ex.Next()) {
        TopLoc_Location location;
        const auto tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), location);
        if (tri.IsNull())
            continue;
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const gp_Pnt p = tri->Node(i).Transformed(location.Transformation());
            bounds.add(Vec3{p.X(), p.Y(), p.Z()});
        }
    }
}
} // namespace

Bounds exactBounds(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    Bounds b;
    if (box.IsVoid())
        return b;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    b.add(Vec3{x0, y0, z0});
    b.add(Vec3{x1, y1, z1});
    addSurfaceSamples(shape, b);
    return b;
}

Vec3 baseSize(const Node& node)
{
    return node.isGroup() ? cacheFor(node).bounds.size() : node.size;
}

Vec3 dimensions(const Node& node)
{
    const Vec3 b = baseSize(node);
    return {b.x * std::abs(node.scale.x), b.y * std::abs(node.scale.y),
            b.z * std::abs(node.scale.z)};
}

Bounds worldBounds(const Node& node)
{
    // Measuring the transformed B-Rep with the kernel takes hundreds of
    // milliseconds for curved shapes, and this runs on every mouse move.
    GeometryCache& c = cacheFor(node);
    const Mat3 m = node.transform().linear;
    Bounds out;
    auto symmetric = [&](const Vec3& half) {
        out.add(node.position - half);
        out.add(node.position + half);
        return out;
    };

    // Right-angle rotations keep a box a box: transforming it is exact.
    bool axisAligned = true;
    for (int i = 0; i < 3; ++i) {
        int terms = 0;
        for (int j = 0; j < 3; ++j)
            terms += std::abs(m.m[i][j]) > 1e-9;
        axisAligned &= terms == 1;
    }
    if (axisAligned) {
        out.add(node.transform().apply(c.bounds.min));
        out.add(node.transform().apply(c.bounds.max));
        return out;
    }

    const Vec3 h = node.size * 0.5;
    Vec3 e;
    switch (node.kind) {
    case ShapeKind::Sphere:
        for (int i = 0; i < 3; ++i)
            e[i] = std::hypot(m.m[i][0] * h.x, m.m[i][1] * h.y, m.m[i][2] * h.z);
        return symmetric(e);
    case ShapeKind::Cylinder:
    case ShapeKind::Tube:
        for (int i = 0; i < 3; ++i)
            e[i] = std::hypot(m.m[i][0] * h.x, m.m[i][1] * h.y) + std::abs(m.m[i][2] * h.z);
        return symmetric(e);
    case ShapeKind::Cone: {
        Vec3 lo, hi;
        for (int i = 0; i < 3; ++i) {
            const double rim = std::hypot(m.m[i][0] * h.x, m.m[i][1] * h.y);
            const double apex = m.m[i][2] * h.z; // base centre is at -apex
            lo[i] = std::min(-apex - rim, apex);
            hi[i] = std::max(-apex + rim, apex);
        }
        out.add(node.position + lo);
        out.add(node.position + hi);
        return out;
    }
    case ShapeKind::Box: {
        const double r = std::clamp(node.cornerRadius, 0.0,
                                    std::min({node.size.x, node.size.y, node.size.z}) * 0.49);
        for (int i = 0; i < 3; ++i)
            e[i] = std::abs(m.m[i][0]) * (h.x - r) + std::abs(m.m[i][1]) * (h.y - r) +
                   std::abs(m.m[i][2]) * (h.z - r) + r;
        return symmetric(e);
    }
    case ShapeKind::Torus: {
        const double minor = h.z, major = h.x - minor;
        if (std::abs(h.x - h.y) < 1e-9 && major > minor) {
            for (int i = 0; i < 3; ++i)
                e[i] = major * std::hypot(m.m[i][0], m.m[i][1]) + minor;
            return symmetric(e);
        }
        break;
    }
    default: break;
    }

    // Imports are measured from their triangles (the B-Rep may not exist yet),
    // once per orientation because they can be very detailed.
    if (node.kind == ShapeKind::Imported || node.keepsParts()) {
        if (!c.rotated || c.rotated->first.m != m.m) {
            Bounds turned;
            const Mesh& mesh = localMesh(node);
            for (size_t i = 0; i < mesh.positions.size(); i += 3)
                turned.add(m * Vec3{mesh.positions[i], mesh.positions[i + 1],
                                    mesh.positions[i + 2]});
            c.rotated = {m, turned};
        }
        out.add(node.position + c.rotated->second.min);
        out.add(node.position + c.rotated->second.max);
        return out;
    }

    // Every extreme of a flat-faced shape is a mesh vertex.
    if (allFacesPlanar(c.shape)) {
        const Mesh& mesh = localMesh(node);
        for (size_t i = 0; i < mesh.positions.size(); i += 3)
            out.add(node.position +
                    m * Vec3{mesh.positions[i], mesh.positions[i + 1], mesh.positions[i + 2]});
        return out;
    }

    // Tilted curved groups: ask the kernel once per orientation, not per move.
    if (!c.rotated || c.rotated->first.m != m.m) {
        Node still = node;
        still.position = {};
        c.rotated = {m, exactBounds(worldShape(still))};
    }
    out.add(node.position + c.rotated->second.min);
    out.add(node.position + c.rotated->second.max);
    return out;
}

void resizeOnFloor(Node& node, int axis, double mm, bool uniform)
{
    const Vec3 before = dimensions(node);
    const double bottom = worldBounds(node).min.z;
    if (uniform)
        for (int i = 0; i < 3; ++i)
            setDimension(node, i, before[i] * mm / before[axis]);
    else
        setDimension(node, axis, mm);
    node.position.z += bottom - worldBounds(node).min.z;
}

void setDimension(Node& node, int axis, double mm)
{
    if (!std::isfinite(mm) || mm < kMinSize || mm > 1e5)
        throw GeometryError("Sizes must be between 0.01 mm and 100 000 mm.");
    if (node.isGroup())
        node.scale[axis] = (node.scale[axis] < 0 ? -1 : 1) * mm / baseSize(node)[axis];
    else
        node.size[axis] = mm;
}

double volume(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return std::abs(props.Mass());
}

bool isValidSolid(const TopoDS_Shape& shape)
{
    return !shape.IsNull() && TopExp_Explorer(shape, TopAbs_SOLID).More() &&
           BRepCheck_Analyzer(shape, true, true).IsValid(); // parallel
}

namespace {
void visitParts(const Node& node, const Affine& outer, bool hole, const PartVisitor& visit)
{
    if (!node.keepsParts())
        return visit(node, outer, hole || node.hole);
    const Affine inner = outer * node.transform();
    for (const auto& child : node.children)
        visitParts(*child, inner, hole || node.hole, visit);
}
} // namespace

void forEachPart(const Node& node, const PartVisitor& visit)
{
    visitParts(node, {}, false, visit);
}

bool canWeld(const Node& node)
{
    if (node.keepsParts())
        return std::all_of(node.children.begin(), node.children.end(),
                           [](const auto& c) { return canWeld(*c); });
    try {
        checkCombinable(node);
        return true;
    } catch (const GeometryError&) {
        return false;
    }
}

std::optional<double> intersectRay(const Node& node, const Vec3& origin, const Vec3& dir)
{
    const Mesh& mesh = localMesh(node);
    // Work in local space; the ray parameter is preserved by affine maps.
    const Affine inv = node.transform().inverse();
    const Vec3 o = inv.apply(origin), d = inv.linear * dir;
    std::optional<double> best;
    const auto& p = mesh.positions;
    for (size_t i = 0; i + 8 < p.size(); i += 9) {
        const Vec3 a{p[i], p[i + 1], p[i + 2]};
        const Vec3 e1 = Vec3{p[i + 3], p[i + 4], p[i + 5]} - a;
        const Vec3 e2 = Vec3{p[i + 6], p[i + 7], p[i + 8]} - a;
        const Vec3 pv = cross(d, e2);
        const double det = dot(e1, pv);
        if (std::abs(det) < 1e-12)
            continue;
        const Vec3 tv = o - a;
        const double u = dot(tv, pv) / det;
        if (u < 0 || u > 1)
            continue;
        const Vec3 qv = cross(tv, e1);
        const double v = dot(d, qv) / det;
        if (v < 0 || u + v > 1)
            continue;
        const double t = dot(e2, qv) / det;
        if (t > 1e-9 && (!best || t < *best))
            best = t;
    }
    return best;
}

void exportStep(const std::vector<NodePtr>& nodes, const std::filesystem::path& path)
{
    // STEP stores surfaces, so each triangle would become a CAD face of its
    // own: far too slow, and no program would open the result happily.
    for (const auto& n : nodes)
        if (n->visible && !n->hole)
            forEachPart(*n, [](const Node& part, const Affine&, bool hole) {
                if (!hole && part.kind == ShapeKind::Imported && part.model->isMesh() &&
                    part.model->triangles.size() / 3 > kMaxBooleanTriangles)
                    throw GeometryError("\"" + part.name + "\" is too detailed for STEP. "
                                        "Export as STL, 3MF or OBJ instead.");
            });
    const TopoDS_Compound compound = exportCompound(nodes);
    // OCCT prints transfer statistics to stdout by default.
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_PrinterOStream));
    STEPControl_Writer writer;
    if (writer.Transfer(compound, STEPControl_AsIs) != IFSelect_RetDone ||
        writer.Write(utf8(path).c_str()) != IFSelect_RetDone)
        throw GeometryError("The STEP file could not be written.");
}

} // namespace tf
