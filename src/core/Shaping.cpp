#include "core/Shaping.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRep_Tool.hxx>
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
