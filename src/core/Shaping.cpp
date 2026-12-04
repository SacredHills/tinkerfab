#include "core/Shaping.h"
#include "core/Import.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRepBndLib.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRep_Tool.hxx>
#include <gp_Ax2.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <GProp_GProps.hxx>
#include <Geom2d_Curve.hxx>
#include <ShapeFix_Solid.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Solid.hxx>

#include <algorithm>
#include <cmath>

namespace tf {

namespace {

void requireExact(const Node& node)
{
    if (node.keepsParts())
        throw GeometryError("Ungroup \"" + node.name + "\" first, then shape one part.");
    if (node.kind == ShapeKind::Imported && node.model && node.model->isMesh())
        throw GeometryError("This works on shapes made here and STEP files, not on triangle "
                            "meshes (STL, OBJ, 3MF, screws and nuts).");
}

// The result as an object of its own, looking like the one it came from.
Node baked(const Node& from, const TopoDS_Shape& shape)
{
    Node n;
    n.id = from.id;
    n.name = from.name;
    n.kind = ShapeKind::Imported;
    n.model = makeBrepModel(shape);
    n.size = n.model->size;
    n.position = exactBounds(shape).center();
    n.color = from.color;
    n.transparency = from.transparency;
    n.hole = from.hole;
    n.visible = from.visible;
    n.locked = from.locked;
    return n;
}

// The normal of the face where this edge's point at `fraction` lies.
std::optional<gp_Dir> normalOnEdge(const TopoDS_Edge& edge, const TopoDS_Face& face)
{
    double first = 0, last = 0;
    const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(edge, face, first, last);
    if (curve.IsNull())
        return std::nullopt;
    const gp_Pnt2d uv = curve->Value((first + last) / 2);
    const BRepAdaptor_Surface surface(face);
    BRepLProp_SLProps props(surface, uv.X(), uv.Y(), 1, 1e-7);
    if (!props.IsNormalDefined())
        return std::nullopt;
    gp_Dir n = props.Normal();
    if (face.Orientation() == TopAbs_REVERSED)
        n.Reverse();
    return n;
}

TopoDS_Solid onlySolid(const TopoDS_Shape& shape)
{
    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(shape, TopAbs_SOLID, solids);
    if (solids.Extent() != 1)
        throw GeometryError("Hollowing works on one solid piece at a time.");
    return TopoDS::Solid(solids(1));
}

} // namespace

namespace {

using P2 = std::array<double, 2>;

Vec3 outwardNormal(const TopoDS_Face& face, double s, double t)
{
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    gp_Pnt p;
    gp_Vec n;
    BRepGProp_Face(face).Normal(u0 + (u1 - u0) * s, v0 + (v1 - v0) * t, p, n);
    return n.Magnitude() > 1e-12 ? normalized({n.X(), n.Y(), n.Z()}) : Vec3{};
}

Vec3 vec(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }

// The two ends of a shape pulled up along `d`, if that is what this is.
struct Prism {
    Vec3 d;
    double low = 0, high = 0;
    std::vector<TopoDS_Face> top;
};

std::optional<Prism> asPrism(const TopoDS_Shape& shape, const Vec3& d)
{
    Prism out{d, 1e300, -1e300, {}};
    std::vector<std::pair<double, TopoDS_Face>> ends;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face face = TopoDS::Face(ex.Current());
        const bool flat = BRepAdaptor_Surface(face).GetType() == GeomAbs_Plane;
        const Vec3 n = outwardNormal(face, 0.5, 0.5);
        if (flat && std::abs(dot(n, d)) > 0.9999) {
            const TopExp_Explorer corner(face, TopAbs_VERTEX);
            const double at = dot(vec(BRep_Tool::Pnt(TopoDS::Vertex(corner.Current()))), d);
            ends.emplace_back(at, face);
            out.low = std::min(out.low, at);
            out.high = std::max(out.high, at);
            continue;
        }
        for (double s : {0.1, 0.5, 0.9})
            if (std::abs(dot(outwardNormal(face, s, 0.5), d)) > 1e-4)
                return std::nullopt;
    }
    if (ends.empty() || out.high - out.low < 1e-6)
        return std::nullopt;
    for (const auto& [at, face] : ends) {
        if (std::abs(at - out.high) < 1e-5)
            out.top.push_back(face);
        else if (std::abs(at - out.low) > 1e-5)
            return std::nullopt; // a step: not one outline pulled up
    }
    return out;
}

bool straight(const TopoDS_Edge& edge)
{
    const BRepAdaptor_Curve curve(edge);
    const double a = curve.FirstParameter(), b = curve.LastParameter();
    const Vec3 from = vec(curve.Value(a)), along = vec(curve.Value(b)) - from;
    if (length(along) < 1e-9)
        return false;
    for (double t : {0.25, 0.5, 0.75})
        if (length(cross(vec(curve.Value(a + (b - a) * t)) - from, along)) / length(along) > 1e-4)
            return false;
    return true;
}

// Curves through the corners that turn gently. At each corner the handles are a
// third of the shorter side meeting there: a long side that took a third of its
// own length would swing far enough to cross a thin shape's other edge.
Outline rounded(const std::vector<P2>& points)
{
    const std::size_t n = points.size();
    auto minus = [](const P2& a, const P2& b) { return P2{a[0] - b[0], a[1] - b[1]}; };
    auto unit = [](const P2& a) {
        const double l = std::hypot(a[0], a[1]);
        return l > 1e-12 ? P2{a[0] / l, a[1] / l} : P2{0, 0};
    };
    std::vector<std::optional<P2>> tangent(n);
    for (std::size_t i = 0; i < n; ++i) {
        const P2 in = unit(minus(points[i], points[(i + n - 1) % n]));
        const P2 out = unit(minus(points[(i + 1) % n], points[i]));
        if (in[0] * out[0] + in[1] * out[1] > std::cos(55 * kPi / 180))
            tangent[i] = unit({in[0] + out[0], in[1] + out[1]});
    }
    auto length2 = [&](std::size_t i, std::size_t j) {
        return std::hypot(points[j][0] - points[i][0], points[j][1] - points[i][1]);
    };
    auto reach = [&](std::size_t i) {
        return std::min(length2((i + n - 1) % n, i), length2(i, (i + 1) % n)) / 3;
    };
    Outline result{points[0]};
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = (i + 1) % n;
        const P2 a = points[i], b = points[j], side = minus(b, a);
        result.push_back(tangent[i] ? P2{a[0] + (*tangent[i])[0] * reach(i),
                                         a[1] + (*tangent[i])[1] * reach(i)}
                                    : P2{a[0] + side[0] / 3, a[1] + side[1] / 3});
        result.push_back(tangent[j] ? P2{b[0] - (*tangent[j])[0] * reach(j),
                                         b[1] - (*tangent[j])[1] * reach(j)}
                                    : P2{b[0] - side[0] / 3, b[1] - side[1] / 3});
        result.push_back(b);
    }
    return result;
}

} // namespace

bool canSmooth(const Node& node)
{
    return node.kind == ShapeKind::Imported && node.model && !node.model->isMesh() &&
           node.text.empty();
}

Node smoothed(const Node& node)
{
    const char* const wrong = "Smooth outline works on shapes pulled up from a sketch's "
                              "straight lines.";
    if (!canSmooth(node))
        throw GeometryError(wrong);
    try {
        const TopoDS_Shape shape = localShape(node);
        std::optional<Prism> prism = asPrism(shape, {0, 0, 1});
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More() && !prism; ex.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Plane)
                prism = asPrism(shape, outwardNormal(TopoDS::Face(ex.Current()), 0.5, 0.5));
        if (!prism)
            throw GeometryError(wrong);
        const Vec3 d = prism->d;
        const Vec3 u = std::abs(d.z) > 0.9999 ? Vec3{1, 0, 0} : normalized(cross({0, 0, 1}, d));
        const Vec3 v = cross(d, u);

        std::vector<Outline> outlines;
        Bounds flat; // of the new curves, to put them back where they were
        for (const TopoDS_Face& face : prism->top)
            for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next()) {
                std::vector<P2> points;
                for (BRepTools_WireExplorer e(TopoDS::Wire(w.Current()), face); e.More();
                     e.Next()) {
                    if (!straight(e.Current()))
                        throw GeometryError("This outline already has curves.");
                    const Vec3 p = vec(BRep_Tool::Pnt(e.CurrentVertex()));
                    points.push_back({dot(p, u), dot(p, v)});
                }
                if (points.size() < 3)
                    throw GeometryError(wrong);
                outlines.push_back(rounded(points));
                const Outline& o = outlines.back();
                for (std::size_t i = 0; i + 3 < o.size(); i += 3)
                    for (int k = 0; k <= 200; ++k) {
                        const double t = k / 200.0, s = 1 - t;
                        auto at = [&](int c) {
                            return s * s * s * o[i][c] + 3 * s * s * t * o[i + 1][c] +
                                   3 * s * t * t * o[i + 2][c] + t * t * t * o[i + 3][c];
                        };
                        flat.add(Vec3{at(0), at(1), 0});
                    }
            }

        const auto pulled = makeExtrudedModel({outlines}, prism->high - prism->low, true);
        Affine back;
        for (int r = 0; r < 3; ++r)
            back.linear.m[r] = {u[r], v[r], d[r]};
        const Vec3 middle = flat.center();
        back.translation = u * middle.x + v * middle.y + d * ((prism->low + prism->high) / 2);
        const TopoDS_Shape result = applyAffine(pulled->brep, back);

        Node out = node;
        out.cache.reset();
        out.model = makeBrepModel(result);
        out.size = out.model->size;
        out.position = node.transform().apply(exactBounds(result).center());
        return out;
    } catch (const Standard_Failure&) {
        throw GeometryError("This outline could not be smoothed.");
    }
}

std::vector<EdgeLine> sharpEdges(const Node& node)
{
    requireExact(node);
    std::vector<EdgeLine> out;
    try {
        const TopoDS_Shape shape = worldShape(node);
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);
        TopTools_IndexedDataMapOfShapeListOfShape faces;
        TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, faces);
        const double deflection =
            std::clamp(length(exactBounds(shape).size()) * 0.002, 0.01, 0.5);
        for (int i = 1; i <= edges.Extent(); ++i) {
            const TopoDS_Edge edge = TopoDS::Edge(edges(i));
            if (BRep_Tool::Degenerated(edge) || !faces.Contains(edge))
                continue;
            const auto& around = faces.FindFromKey(edge);
            if (around.Extent() != 2 || around.First().IsSame(around.Last()))
                continue; // a seam
            const auto a = normalOnEdge(edge, TopoDS::Face(around.First()));
            const auto b = normalOnEdge(edge, TopoDS::Face(around.Last()));
            if (a && b && a->Dot(*b) > 0.999)
                continue; // already smooth
            const BRepAdaptor_Curve curve(edge);
            const GCPnts_TangentialDeflection points(curve, 0.2, deflection);
            EdgeLine line{i, {}};
            for (int k = 1; k <= points.NbPoints(); ++k) {
                const gp_Pnt p = points.Value(k);
                line.points.push_back({p.X(), p.Y(), p.Z()});
            }
            out.push_back(std::move(line));
        }
    } catch (const Standard_Failure&) {
        throw GeometryError("The edges of this shape could not be read.");
    }
    return out;
}

Node finishEdges(const Node& node, const std::vector<int>& chosen, double size, bool bevel)
{
    requireExact(node);
    if (!std::isfinite(size) || size < 0.01 || size > 1e4)
        throw GeometryError("The size must be at least 0.01 mm.");
    if (chosen.empty())
        throw GeometryError("Pick at least one edge.");
    const char* const tooBig =
        "That is too large for these edges. Try a smaller size or fewer edges.";
    try {
        const TopoDS_Shape shape = worldShape(node);
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);
        auto apply = [&](auto& maker) {
            for (int i : chosen) {
                if (i < 1 || i > edges.Extent())
                    throw GeometryError("One of those edges no longer exists.");
                maker.Add(size, TopoDS::Edge(edges(i)));
            }
            maker.Build();
            if (!maker.IsDone())
                throw GeometryError(tooBig);
            return TopoDS_Shape(maker.Shape());
        };
        TopoDS_Shape result;
        if (bevel) {
            BRepFilletAPI_MakeChamfer maker(shape);
            result = apply(maker);
        } else {
            BRepFilletAPI_MakeFillet maker(shape);
            result = apply(maker);
        }
        if (result.IsNull() || !isValidSolid(result) || volume(result) < 1e-6)
            throw GeometryError(tooBig);
        const Vec3 before = exactBounds(shape).size(), after = exactBounds(result).size();
        for (int k = 0; k < 3; ++k) // a runaway blend grows far outside the shape
            if (after[k] > before[k] * 1.01 + 0.01)
                throw GeometryError(tooBig);
        return baked(node, result);
    } catch (const Standard_Failure&) {
        throw GeometryError(tooBig);
    }
}

namespace {

// A solid of radius `outer` at the ridges and `inner` in the grooves, from z0 to
// z1 about the Z axis. Diamonds are a checkerboard of ridge and groove points.
TopoDS_Shape knurlSolid(const KnurlSpec& spec, double outer, double inner, double z0, double z1)
{
    const int columns = 2 * spec.count;
    int rows = 1; // straight ridges run the whole way
    if (spec.diamond) { // diamonds a little taller than wide, like a metal knurl
        const double half = kPi * outer / spec.count * 1.7;
        rows = std::max(2, int(std::lround((z1 - z0) / half)));
    }
    if (2 * columns * rows > 8000)
        throw GeometryError("That knurl is too fine for this size. Use fewer grooves.");

    std::vector<float> v;
    for (int j = 0; j <= rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const bool ridge = (i + (spec.diamond ? j : 0)) % 2 == 0;
            const double r = ridge ? outer : inner, a = i * kPi / spec.count;
            v.insert(v.end(), {float(r * std::cos(a)), float(r * std::sin(a)),
                               float(z0 + (z1 - z0) * j / rows)});
        }
    std::vector<std::uint32_t> t;
    auto at = [&](int i, int j) { return std::uint32_t(j * columns + (i + columns) % columns); };
    auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        t.insert(t.end(), {a, b, c});
    };
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            // Split each cell along the diagonal that joins its two groove points.
            if (!spec.diamond || (i + j) % 2 == 0) {
                triangle(at(i, j), at(i + 1, j), at(i, j + 1));
                triangle(at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
            } else {
                triangle(at(i, j), at(i + 1, j), at(i + 1, j + 1));
                triangle(at(i, j), at(i + 1, j + 1), at(i, j + 1));
            }
        }
    const auto bottom = std::uint32_t(v.size() / 3), top = bottom + 1;
    v.insert(v.end(), {0, 0, float(z0), 0, 0, float(z1)});
    for (int i = 0; i < columns; ++i) {
        triangle(bottom, at(i + 1, 0), at(i, 0));
        triangle(top, at(i, rows), at(i + 1, rows));
    }

    Bounds bounds;
    for (std::size_t i = 0; i < v.size(); i += 3)
        bounds.add(Vec3{v[i], v[i + 1], v[i + 2]});
    Node solid;
    solid.kind = ShapeKind::Imported;
    solid.model = makeMeshModel(std::move(v), std::move(t));
    solid.size = solid.model->size;
    solid.position = bounds.center();
    return worldShape(solid);
}

} // namespace

Node knurled(const Node& node, const KnurlSpec& spec)
{
    requireExact(node);
    if (spec.count < 8 || spec.count > 200)
        throw GeometryError("Use between 8 and 200 grooves.");
    if (!std::isfinite(spec.depth) || spec.depth < 0.05)
        throw GeometryError("The depth must be at least 0.05 mm.");
    if (!(spec.smoothTop >= 0) || !(spec.smoothBottom >= 0))
        throw GeometryError("The smooth bands cannot be negative.");
    const char* const wrong = "The knurl could not be cut here. Try another depth or number of "
                              "grooves.";
    try {
        const TopoDS_Shape shape = worldShape(node);
        const Bounds b = exactBounds(shape);
        const Vec3 size = b.size(), centre = b.center();
        if (std::abs(size.x - size.y) > 0.03 * std::max(size.x, size.y))
            throw GeometryError("Knurl works on round objects standing upright.");
        const double radius = std::max(size.x, size.y) / 2;
        if (spec.depth > radius / 4)
            throw GeometryError("That is too deep for something this small.");
        // Reach past an end with no smooth band, so no thin lip is left there.
        const double z0 = spec.smoothBottom > 0 ? b.min.z + spec.smoothBottom : b.min.z - 0.5;
        const double z1 = spec.smoothTop > 0 ? b.max.z - spec.smoothTop : b.max.z + 0.5;
        if (z1 - z0 < 1)
            throw GeometryError("The smooth bands leave no room for the knurl.");

        // Ridges stand a hair proud, which leaves small flats on their tips.
        const double crest = radius + std::min(0.06, spec.depth / 5);
        const TopoDS_Shape teeth = knurlSolid(spec, crest, radius - spec.depth, z0, z1);
        const TopoDS_Shape around =
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, z0), gp_Dir(0, 0, 1)), 2 * radius + 2,
                                     z1 - z0)
                .Shape();
        BRepAlgoAPI_Cut ring(around, teeth);
        if (!ring.IsDone())
            throw GeometryError(wrong);
        Affine place;
        place.translation = {centre.x, centre.y, 0};
        BRepAlgoAPI_Cut cut(shape, applyAffine(ring.Shape(), place));
        if (!cut.IsDone())
            throw GeometryError(wrong);
        const TopoDS_Shape result = cut.Shape();
        if (result.IsNull() || !isValidSolid(result) || volume(result) < 1e-6 ||
            volume(result) > volume(shape) - 1e-3)
            throw GeometryError(wrong);
        return baked(node, result);
    } catch (const Standard_Failure&) {
        throw GeometryError(wrong);
    }
}

Node hollowed(const Node& node, double wall, OpenSide open)
{
    requireExact(node);
    const char* const failed =
        "This shape could not be hollowed with that wall. Try a thinner wall.";
    if (!std::isfinite(wall) || wall < 0.05)
        throw GeometryError("The wall must be at least 0.05 mm thick.");
    try {
        const TopoDS_Shape shape = worldShape(node);
        const TopoDS_Solid solid = onlySolid(shape);
        const Vec3 size = exactBounds(solid).size();
        if (2 * wall >= std::min({size.x, size.y, size.z}))
            throw GeometryError("The wall is too thick to leave any hollow inside.");

        TopoDS_Shape result;
        if (open == OpenSide::None) {
            BRepOffsetAPI_MakeOffsetShape offset;
            offset.PerformByJoin(solid, -wall, 1e-4);
            if (!offset.IsDone())
                throw GeometryError(failed);
            TopExp_Explorer shell(offset.Shape(), TopAbs_SHELL);
            if (!shell.More())
                throw GeometryError(failed);
            ShapeFix_Solid fix;
            const TopoDS_Solid inside = fix.SolidFromShell(TopoDS::Shell(shell.Current()));
            if (volume(inside) < 1e-6 || volume(inside) >= volume(solid))
                throw GeometryError(failed);
            BRepAlgoAPI_Cut cut(solid, inside);
            if (!cut.IsDone() || cut.HasErrors())
                throw GeometryError(failed);
            result = cut.Shape();
        } else {
            const gp_Dir wanted = open == OpenSide::Top      ? gp_Dir(0, 0, 1)
                                  : open == OpenSide::Bottom ? gp_Dir(0, 0, -1)
                                  : open == OpenSide::Front  ? gp_Dir(0, -1, 0)
                                  : open == OpenSide::Back   ? gp_Dir(0, 1, 0)
                                  : open == OpenSide::Left   ? gp_Dir(-1, 0, 0)
                                                             : gp_Dir(1, 0, 0);
            TopoDS_Shape face;
            double furthest = -1e18;
            for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
                const TopoDS_Face f = TopoDS::Face(ex.Current());
                const BRepAdaptor_Surface surface(f);
                if (surface.GetType() != GeomAbs_Plane)
                    continue;
                gp_Dir n = surface.Plane().Axis().Direction();
                if (!surface.Plane().Direct())
                    n.Reverse();
                if (f.Orientation() == TopAbs_REVERSED)
                    n.Reverse();
                if (n.Dot(wanted) < 0.999)
                    continue;
                GProp_GProps props;
                BRepGProp::SurfaceProperties(f, props);
                const double along = props.CentreOfMass().XYZ().Dot(wanted.XYZ());
                if (along > furthest) {
                    furthest = along;
                    face = f;
                }
            }
            if (face.IsNull())
                throw GeometryError("There is no flat face on that side to open. Choose another "
                                    "side or Closed.");
            TopTools_ListOfShape removed;
            removed.Append(face);
            BRepOffsetAPI_MakeThickSolid thick;
            thick.MakeThickSolidByJoin(solid, removed, -wall, 1e-4);
            if (!thick.IsDone())
                throw GeometryError(failed);
            result = thick.Shape();
        }
        const double before = volume(solid), after = volume(result);
        if (result.IsNull() || !isValidSolid(result) || after < 1e-6 || after > before * 0.999)
            throw GeometryError(failed);
        return baked(node, result);
    } catch (const Standard_Failure&) {
        throw GeometryError(failed);
    }
}

std::vector<Node> patternCopies(const std::vector<NodePtr>& nodes, const PatternSpec& spec)
{
    if (nodes.empty())
        throw GeometryError("Select something to repeat.");
    const long long total =
        spec.circle ? spec.count : static_cast<long long>(spec.countX) * spec.countY;
    if (spec.countX < 1 || spec.countY < 1 || total < 2)
        throw GeometryError("A pattern needs at least two in total.");
    if (total > 200 || (total - 1) * static_cast<long long>(nodes.size()) > 400)
        throw GeometryError("That is too many copies (the limit is 200).");

    std::vector<Node> out;
    if (!spec.circle) {
        for (int y = 0; y < spec.countY; ++y)
            for (int x = 0; x < spec.countX; ++x) {
                if (!x && !y)
                    continue;
                for (const auto& n : nodes) {
                    Node copy = *n;
                    copy.position = copy.position + Vec3{x * spec.stepX, y * spec.stepY, 0};
                    out.push_back(std::move(copy));
                }
            }
        return out;
    }

    if (!(spec.radius > 0) || !(std::abs(spec.angle) > 0) || std::abs(spec.angle) > 360)
        throw GeometryError("Give the circle a radius and an angle of up to 360 degrees.");
    Bounds all;
    for (const auto& n : nodes) {
        const Bounds b = worldBounds(*n);
        all.add(b.min);
        all.add(b.max);
    }
    const Vec3 centre = all.center() - Vec3{spec.radius, 0, 0};
    // A full circle must not put the last copy on top of the original.
    const bool full = std::abs(std::abs(spec.angle) - 360) < 1e-9;
    const double step = spec.angle / (full ? spec.count : spec.count - 1);
    for (int k = 1; k < spec.count; ++k) {
        const double a = step * k * kPi / 180, c = std::cos(a), s = std::sin(a);
        // The whole selection travels together.
        const Vec3 middle = all.center() - centre;
        const Vec3 moved{middle.x * c - middle.y * s, middle.x * s + middle.y * c, middle.z};
        for (const auto& n : nodes) {
            Node copy = *n;
            const Vec3 from = n->position - centre;
            if (spec.turn) {
                copy.position =
                    centre + Vec3{from.x * c - from.y * s, from.x * s + from.y * c, from.z};
                copy.rotation.z = std::remainder(copy.rotation.z + step * k, 360.0);
            } else {
                copy.position = n->position + (moved - middle);
            }
            out.push_back(std::move(copy));
        }
    }
    return out;
}

} // namespace tf
