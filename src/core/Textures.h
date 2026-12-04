#pragma once
#include "core/Geometry.h"

namespace tf {

// Ready-made flat patterns: grips for handling, vents for air.
enum class TextureType { Ridges, Diamond, Dots, Slots, RoundHoles, Honeycomb };

struct TextureSpec {
    TextureType type = TextureType::Ridges;
    double width = 40, depth = 30; // the area covered, mm
    double spacing = 2;            // from one ridge, dot or opening to the next
    double size = 0.7;             // ridge width, dot or hole diameter, slot width
    double height = 0.7;           // thickness from bottom to top
};

// Sensible spacing, size and height for a type, keeping the area.
TextureSpec textureDefaults(TextureType type);
// Vents and cut grips start as holes; raised dots start solid.
bool textureStartsAsHole(TextureType type);
// The whole pattern as one object, standing on the floor, centred on the origin.
// Throws GeometryError if the settings make no sense or too many pieces.
Node makeTextureNode(const TextureSpec& spec);

} // namespace tf
