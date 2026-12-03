#pragma once
#include "core/Node.h"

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

// Distance along the ray to the first triangle hit, if any (parent space).
std::optional<double> intersectRay(const Node& node, const Vec3& origin, const Vec3& dir);

// Export the visible, solid (non-hole) nodes. Throws GeometryError on failure.
void exportStl(const std::vector<NodePtr>& nodes, const std::filesystem::path& path, bool ascii);
void exportStep(const std::vector<NodePtr>& nodes, const std::filesystem::path& path);

} // namespace tf
