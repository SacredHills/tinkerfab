#pragma once
#include "core/Geometry.h"

#include <cstdint>
#include <optional>
#include <vector>

// Simple sculpting: shapes are melted together into an even triangle skin
// ("clay"), which brushes then push around.
namespace tf {

struct ClayMesh {
    std::vector<float> vertices;          // mm, in the scene
    std::vector<std::uint32_t> triangles; // three per triangle, closed surface
};

// Melt objects into one skin. Holes carve it. `softness` is how far apart (mm)
// surfaces still flow into each other; `detail` is the number of cells along
// the longest side.
ClayMesh blendClay(const std::vector<NodePtr>& nodes, double softness, int detail);

// A clay object made from a skin, in place.
Node makeClayNode(const ClayMesh& mesh);
// Give an existing clay object a new skin.
void setClay(Node& node, const ClayMesh& mesh);
ClayMesh clayOf(const Node& node);

// Crease cuts a sharp groove and Ridge raises a sharp line; Pinch gathers the
// surface towards the brush.
enum class Brush { Pull, Push, Puff, Smooth, Flatten, Grab, Crease, Pinch, Ridge };

// A skin being sculpted. Brushes move points. Where a brush is smaller than the
// triangles under it, they are first split so there is something to shape; the
// skin stays closed.
class ClaySculpt {
public:
    struct Hit {
        Vec3 point, normal;
        double distance = 0;
    };

    // Splitting stops here, to keep the program quick.
    static constexpr std::size_t kMostPoints = 300'000;

    explicit ClaySculpt(ClayMesh mesh);

    void setAddDetail(bool on) { addDetail_ = on; }
    // The detail limit has stopped a brush from splitting further.
    bool full() const { return full_; }
    // The point of the skin closest to p.
    Vec3 nearest(const Vec3& p) const;

    const ClayMesh& mesh() const { return mesh_; }
    const std::vector<float>& normals() const { return normals_; } // one per vertex

    // Repeat every stroke on the other side of the plane x = value.
    void setMirror(std::optional<double> x) { mirror_ = x; }

    std::optional<Hit> raycast(const Vec3& origin, const Vec3& dir) const;
    // One touch of a brush. Strength is 0..1.
    void dab(Brush brush, const Vec3& centre, double radius, double strength);
    // Take hold around a point, then move it by `delta` from where it started.
    void beginGrab(const Vec3& centre, double radius);
    void grab(const Vec3& delta);
    // Let go: split whatever the drag stretched.
    void endGrab();

private:
    struct Held {
        std::uint32_t vertex;
        Vec3 start;
        double near, far; // weights for the brush and its mirror image
    };
    Vec3 point(std::uint32_t i) const;
    Vec3 normal(std::uint32_t i) const;
    void move(std::uint32_t i, const Vec3& to);
    Vec3 mirrored(const Vec3& p) const;
    void updateNormals();
    // Split triangles within `radius` of the brush (and its mirror image) until
    // their sides are short enough to take its shape.
    void addDetail(const Vec3& centre, double radius);
    void splitEdge(std::uint32_t a, std::uint32_t b, std::vector<std::uint32_t>& changed);
    void findNeighbours(std::uint32_t i);

    ClayMesh mesh_;
    std::vector<float> normals_;
    std::vector<std::vector<std::uint32_t>> neighbours_;
    std::vector<std::vector<std::uint32_t>> faces_; // triangles around each point
    std::vector<Held> held_;
    Vec3 grabCentre_, grabbed_;
    double grabRadius_ = 0;
    bool addDetail_ = true, full_ = false;
    std::optional<double> mirror_;
};

} // namespace tf
