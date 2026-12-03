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
#include <StlAPI_Writer.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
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
    } else {
        os << n.size.x << ',' << n.size.y << ',' << n.size.z << ',' << n.cornerRadius << ','
           << n.sides << ',' << n.wall;
    }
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
    op.Build();
    if (!op.IsDone() || op.HasErrors())
        throw GeometryError("These shapes could not be combined. Try moving them slightly.");
    return op.Shape();
}

TopoDS_Shape buildGroup(const Node& n)
{
    if (n.children.empty())
        throw GeometryError("A group needs at least one object.");
    std::vector<TopoDS_Shape> solids, holes;
    for (const auto& c : n.children)
        (c->hole && n.op == GroupOp::Combine ? holes : solids).push_back(worldShape(*c));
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
    if (isValidSolid(unify.Shape()))
        result = unify.Shape();
    if (!isValidSolid(result))
        throw GeometryError("Combining these shapes produced a broken solid, so it was cancelled.");
    return result;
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

std::uint64_t nextMeshSerial()
{
    static std::atomic<std::uint64_t> serial{0};
    return ++serial;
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

    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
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
    case ShapeKind::Group: return false;
    default: return true;
    }
}

Mesh stretchedUnitMesh(const Node& n)
{
    constexpr double kUnit = 20;
    static std::map<std::pair<ShapeKind, int>, Mesh> units;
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

    Mesh mesh = it->second;
    mesh.serial = nextMeshSerial();
    const Vec3 f = n.size * (1 / kUnit);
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
        builder.Add(compound, worldShape(*n));
        ++count;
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
    return c.shape;
}

const Mesh& localMesh(const Node& node)
{
    GeometryCache& c = cacheFor(node);
    if (!c.mesh)
        c.mesh = scalable(node) ? stretchedUnitMesh(node) : tessellate(c.shape, c.bounds);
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

    if (allFacesPlanar(c.shape)) { // every extreme is a mesh vertex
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
           BRepCheck_Analyzer(shape).IsValid();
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

void exportStl(const std::vector<NodePtr>& nodes, const std::filesystem::path& path, bool ascii)
{
    const TopoDS_Compound compound = exportCompound(nodes);
    BRepMesh_IncrementalMesh mesher(compound, 0.02, false, 0.15, false);
    StlAPI_Writer writer;
    writer.ASCIIMode() = ascii;
    if (!writer.Write(compound, utf8(path).c_str()))
        throw GeometryError("The STL file could not be written.");
}

void exportStep(const std::vector<NodePtr>& nodes, const std::filesystem::path& path)
{
    const TopoDS_Compound compound = exportCompound(nodes);
    // OCCT prints transfer statistics to stdout by default.
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_PrinterOStream));
    STEPControl_Writer writer;
    if (writer.Transfer(compound, STEPControl_AsIs) != IFSelect_RetDone ||
        writer.Write(utf8(path).c_str()) != IFSelect_RetDone)
        throw GeometryError("The STEP file could not be written.");
}

} // namespace tf
