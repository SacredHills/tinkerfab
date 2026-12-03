#pragma once
#include "core/Math.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tf {

using NodeId = std::uint64_t;

enum class ShapeKind { Box, Sphere, Cylinder, Cone, Torus, Wedge, Pyramid, Roof, Tube, Polygon, Group, Imported };
// Combine = union of solids minus union of holes. Keep = the parts only travel
// together: nothing is welded, so any amount of detail and every colour stays.
enum class GroupOp { Combine, Intersect, Keep };

struct Color {
    float r = 0.8f, g = 0.3f, b = 0.2f;
    bool operator==(const Color&) const = default;
};

struct GeometryCache; // defined in Geometry.cpp
struct ImportedModel; // defined in Geometry.h
struct ThreadSpec;    // defined in Threads.h

// One object in the scene. Nodes are treated as immutable once they are in a
// Document, so undo snapshots can share them.
struct Node {
    NodeId id = 0;
    std::string name;
    ShapeKind kind = ShapeKind::Box;

    Vec3 size{20, 20, 20};  // primitive width (X), depth (Y), height (Z) in mm
    Vec3 position;          // centre of the object's local bounding box, mm
    Vec3 rotation;          // degrees
    Vec3 scale{1, 1, 1};    // primitives: +1/-1 (mirroring); groups: stretch

    double cornerRadius = 0;  // Box
    int sides = 6;            // Polygon, Pyramid
    double wall = 2;          // Tube

    Color color;
    double transparency = 0;  // 0 opaque .. 0.9
    bool hole = false;
    bool visible = true;
    bool locked = false;

    std::shared_ptr<const ImportedModel> model; // Imported: shared, never modified

    // Set for text objects (an Imported model generated from these).
    std::string text, font;
    bool bold = false;

    // Set for screws, nuts and threaded holes (an Imported model made from it).
    std::shared_ptr<const ThreadSpec> thread;
    // A sculpted skin: drawn smooth, and open to the sculpting brushes.
    bool clay = false;

    GroupOp op = GroupOp::Combine;
    std::vector<std::shared_ptr<const Node>> children; // in group-local coordinates

    mutable std::shared_ptr<GeometryCache> cache;

    bool isGroup() const { return kind == ShapeKind::Group; }
    bool keepsParts() const { return isGroup() && op == GroupOp::Keep; }
    Affine transform() const; // local geometry -> parent space
};

using NodePtr = std::shared_ptr<const Node>;

const char* kindName(ShapeKind kind);
std::optional<ShapeKind> kindFromName(const std::string& name);

// A library entry ("cube", "roundedbox", ...) resting on the ground plane.
Node makeShape(const std::string& libraryId);

} // namespace tf
