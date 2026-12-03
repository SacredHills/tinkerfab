#include "core/Node.h"

#include <stdexcept>

namespace tf {

namespace {
const char* const kKindNames[] = {"Box",  "Sphere",  "Cylinder", "Cone", "Torus",   "Wedge",
                                  "Pyramid", "Roof", "Tube",     "Polygon", "Group", "Imported"};
}

Affine Node::transform() const
{
    return {rotationMatrix(rotation) * scaleMatrix(scale), position};
}

const char* kindName(ShapeKind kind) { return kKindNames[static_cast<int>(kind)]; }

std::optional<ShapeKind> kindFromName(const std::string& name)
{
    for (int i = 0; i <= static_cast<int>(ShapeKind::Imported); ++i)
        if (name == kKindNames[i])
            return static_cast<ShapeKind>(i);
    return std::nullopt;
}

Node makeShape(const std::string& id)
{
    struct Preset {
        const char* id;
        const char* name;
        ShapeKind kind;
        Vec3 size;
        Color color;
        double radius;
        int sides;
    };
    static const Preset presets[] = {
        {"cube", "Cube", ShapeKind::Box, {20, 20, 20}, {0.87f, 0.27f, 0.22f}, 0, 6},
        {"box", "Box", ShapeKind::Box, {40, 25, 12}, {0.93f, 0.55f, 0.16f}, 0, 6},
        {"sphere", "Sphere", ShapeKind::Sphere, {20, 20, 20}, {0.16f, 0.55f, 0.85f}, 0, 6},
        {"cylinder", "Cylinder", ShapeKind::Cylinder, {20, 20, 20}, {0.95f, 0.68f, 0.13f}, 0, 6},
        {"cone", "Cone", ShapeKind::Cone, {20, 20, 20}, {0.55f, 0.32f, 0.72f}, 0, 6},
        {"torus", "Torus", ShapeKind::Torus, {30, 30, 8}, {0.15f, 0.65f, 0.55f}, 0, 6},
        {"wedge", "Wedge", ShapeKind::Wedge, {20, 20, 20}, {0.24f, 0.45f, 0.72f}, 0, 6},
        {"pyramid", "Pyramid", ShapeKind::Pyramid, {20, 20, 20}, {0.90f, 0.75f, 0.15f}, 0, 4},
        {"roof", "Roof", ShapeKind::Roof, {20, 20, 12}, {0.30f, 0.65f, 0.30f}, 0, 6},
        {"tube", "Tube", ShapeKind::Tube, {20, 20, 20}, {0.80f, 0.45f, 0.20f}, 0, 6},
        {"roundedbox", "Rounded box", ShapeKind::Box, {20, 20, 20}, {0.85f, 0.35f, 0.55f}, 3, 6},
        {"polygon", "Polygon", ShapeKind::Polygon, {20, 20, 15}, {0.35f, 0.60f, 0.75f}, 0, 6},
    };
    for (const auto& p : presets) {
        if (id != p.id)
            continue;
        Node n;
        n.name = p.name;
        n.kind = p.kind;
        n.size = p.size;
        n.color = p.color;
        n.cornerRadius = p.radius;
        n.sides = p.sides;
        n.position = {0, 0, p.size.z / 2};
        return n;
    }
    throw std::invalid_argument("unknown library shape: " + id);
}

} // namespace tf
