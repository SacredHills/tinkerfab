#pragma once
#include "core/Geometry.h"

namespace tf {

constexpr std::size_t kMaxImportTriangles = 1'000'000;

struct ImportOptions {
    double unitMm = 1.0;        // STL and OBJ carry no units
    double svgThickness = 3.0;  // mm a flat drawing is pulled up by
};

struct ImportResult {
    Node node;        // resting on the ground, centred on the origin
    std::string note; // anything the person should know; may be empty
};

// STL, OBJ, STEP or SVG, chosen by extension. Throws GeometryError.
ImportResult importFile(const std::filesystem::path& path, const ImportOptions& options = {});

// Whether this kind of file needs ImportOptions::unitMm.
bool importNeedsUnits(const std::filesystem::path& path);

} // namespace tf
