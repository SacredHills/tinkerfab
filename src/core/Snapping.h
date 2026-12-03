#pragma once
#include "core/Geometry.h"

namespace tf {

enum class SnapKind { Corner, Centre, Midpoint, FaceCentre };

struct SnapPoint {
    Vec3 position;
    SnapKind kind;
};

// Points worth catching, found from a mesh's outline edges: where edges meet,
// the middle of straight edges and the centre of circular ones.
std::vector<SnapPoint> outlinePoints(const Mesh& mesh);

// outlinePoints (plus a box's face centres) placed in the scene.
std::vector<SnapPoint> placedPoints(const Node& node, const std::vector<SnapPoint>& local);

struct AlignSnap {
    double shift; // add to the moving bounds to line up
    double value; // the coordinate lined up on
    Bounds other; // what it lined up with
};

// The smallest shift along `axis`, within `tolerance`, that makes an edge or
// centre of `moving` line up with an edge or centre of one of `others`.
std::optional<AlignSnap> alignSnap(const Bounds& moving, const std::vector<Bounds>& others,
                                   int axis, double tolerance);

} // namespace tf
