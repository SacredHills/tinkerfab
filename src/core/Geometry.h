#pragma once
#include "core/Node.h"

#include <functional>
#include <TopoDS_Shape.hxx>

#include <filesystem>
#include <stdexcept>

namespace tf {

// Thrown with a message that is safe to show to a beginner.
class GeometryError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Mesh {
    std::uint64_t serial = 0;            // unique per tessellation (GPU cache key)
    std::vector<float> positions;        // xyz per vertex, three vertices per triangle
    std::vector<float> normals;          // xyz per vertex
    std::vector<float> edges;            // xyz pairs: feature edge segments
    Bounds bounds;
};

// Booleans on meshes finer than this would freeze the app.
constexpr std::size_t kMaxBooleanTriangles = 50'000;

// Geometry read from a file, centred on the origin at its original size.
struct ImportedModel {
    std::uint64_t serial = 0;
    Vec3 size;
    // Either triangles (STL, OBJ) ...
    std::vector<float> vertices; // xyz, shared between triangles
    std::vector<std::uint32_t> triangles;
    bool watertight = false;
    // ... or an exact B-Rep (STEP, SVG).
    TopoDS_Shape brep;
    Mesh display;
    bool isMesh() const { return brep.IsNull(); }
};

// Both centre the geometry. Throw GeometryError for flat or invalid input.
std::shared_ptr<const ImportedModel> makeMeshModel(std::vector<float> vertices,
                                                   std::vector<std::uint32_t> triangles,
                                                   bool smooth = false); // soft shading
std::shared_ptr<const ImportedModel> makeBrepModel(const TopoDS_Shape& shape);

// Throws if the node cannot be built. Cheap for imported objects.
void validate(const Node& node);

// Build a group whose children are in parent coordinates, then move its origin
// to the centre of the result. Does the expensive boolean only once.
void centreGroup(Node& group);

// Cut a node with the flat plane `axis` = `at` into the part below and the part
// above, as baked solids in place. Nothing if the plane does not pass through it.
std::optional<std::pair<Node, Node>> splitNode(const Node& node, int axis, double at);

// B-Rep of the node before its own position/rotation/scale, centred on the
// origin. Cached; rebuilt only when the geometry parameters change.
const TopoDS_Shape& localShape(const Node& node);
const Mesh& localMesh(const Node& node);

// B-Rep with the node's transform applied (exact, not tessellated).
TopoDS_Shape worldShape(const Node& node);

Vec3 baseSize(const Node& node);    // size of localShape's bounding box
Vec3 dimensions(const Node& node);  // baseSize * |scale|
Bounds worldBounds(const Node& node);

// Set the overall width (axis 0), depth (1) or height (2) along the node's own axes.
void setDimension(Node& node, int axis, double millimeters);
// setDimension that keeps the object resting at the same height. With uniform,
// the other two axes scale by the same factor.
void resizeOnFloor(Node& node, int axis, double millimeters, bool uniform);

TopoDS_Shape applyAffine(const TopoDS_Shape& shape, const Affine& a);
Bounds exactBounds(const TopoDS_Shape& shape);
double volume(const TopoDS_Shape& shape);
bool isValidSolid(const TopoDS_Shape& shape);

// The objects that make up `node` as drawn and exported: the node itself, or,
// for a group that keeps its parts, each part. `outer` places the part's parent
// in the node's parent space; `hole` is true if the part or any parent is one.
using PartVisitor = std::function<void(const Node& part, const Affine& outer, bool hole)>;
void forEachPart(const Node& node, const PartVisitor& visit);

// False for meshes with gaps or too many triangles to weld or cut.
bool canWeld(const Node& node);

// Distance along the ray to the first triangle hit, if any (parent space).
std::optional<double> intersectRay(const Node& node, const Vec3& origin, const Vec3& dir);

// Export the visible, solid (non-hole) nodes. Throws GeometryError on failure.
void exportStl(const std::vector<NodePtr>& nodes, const std::filesystem::path& path, bool ascii);
void exportStep(const std::vector<NodePtr>& nodes, const std::filesystem::path& path);

} // namespace tf
