#pragma once
#include "core/Geometry.h"

namespace tf {

// ---- Round or bevel edges ----

struct EdgeLine {
    int index = 0;            // stable for the same object
    std::vector<Vec3> points; // in the scene
};
// The sharp edges of an object that can be rounded.
std::vector<EdgeLine> sharpEdges(const Node& node);
// The object with those edges rounded (or cut flat), as a new solid in place.
Node finishEdges(const Node& node, const std::vector<int>& edges, double size, bool bevel);

// ---- Smooth outline ----

// True for objects that may have been pulled up from an outline.
bool canSmooth(const Node& node);
// A pulled-up shape with the gentle corners of its outline turned into curves.
// Corners that turn sharply (over 55 degrees) stay sharp.
Node smoothed(const Node& node);

// ---- Hollow out ----

enum class OpenSide { None, Top, Bottom, Front, Back, Left, Right };
// The object as a shell `wall` millimetres thick, open on one flat side or closed.
Node hollowed(const Node& node, double wall, OpenSide open);

// ---- Knurl (grip texture) ----

struct KnurlSpec {
    bool diamond = true; // else straight ridges
    int count = 40;      // grooves around
    double depth = 0.35; // mm
    double smoothTop = 0, smoothBottom = 0; // bands left plain, mm
};
// A round object standing upright with a grip cut into its outer side. Anything
// inside the groove depth (holes, pockets) is left as it was.
Node knurled(const Node& node, const KnurlSpec& spec);

// ---- Patterns ----

struct PatternSpec {
    bool circle = false;
    int countX = 3, countY = 1;       // grid
    double stepX = 30, stepY = 30;    // centre to centre, mm
    int count = 6;                    // circle, including the original
    double radius = 30, angle = 360;  // the circle's centre is `radius` to the left
    bool turn = true;                 // turn the copies to follow the circle
};
// The extra copies only: the originals stay where they are.
std::vector<Node> patternCopies(const std::vector<NodePtr>& nodes, const PatternSpec& spec);

} // namespace tf
