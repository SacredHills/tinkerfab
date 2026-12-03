#pragma once
#include "core/Geometry.h"

#include <array>

namespace tf {

constexpr std::size_t kMaxImportTriangles = 1'000'000;

struct ImportOptions {
    double unitMm = 1.0;        // STL and OBJ carry no units
    double svgThickness = 3.0;  // mm a flat drawing is pulled up by
};

struct ImportResult {
    Node node;        // resting on the ground, centred on the origin
    std::string note; // anything the person should know; may be empty
    // 3MF files can hold several objects: the rest, placed relative to `node`.
    std::vector<Node> others;
};

// A closed outline of cubic beziers: a start point, then three points per curve.
using Outline = std::vector<std::array<double, 2>>;

// Pull flat outlines up into one solid. Each group (a letter, say) is filled by
// the non-zero winding rule; groups that overlap are joined. Y points up.
std::shared_ptr<const ImportedModel> makeExtrudedModel(
    const std::vector<std::vector<Outline>>& groups, double thickness);

// STL, OBJ, 3MF, STEP or SVG, chosen by extension. Throws GeometryError.
ImportResult importFile(const std::filesystem::path& path, const ImportOptions& options = {});

// Whether this kind of file needs ImportOptions::unitMm.
bool importNeedsUnits(const std::filesystem::path& path);

} // namespace tf
