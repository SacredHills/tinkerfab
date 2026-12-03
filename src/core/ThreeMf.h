#pragma once
#include "core/Import.h"

#include <map>

namespace tf {

// The parts of a ZIP archive that 3MF needs: stored and deflated entries.
using ZipEntries = std::map<std::string, std::string>; // name -> contents
ZipEntries readZip(const std::string& data);
std::string writeZip(const ZipEntries& entries);

struct MeshData {
    std::string name;
    std::vector<float> vertices;          // mm
    std::vector<std::uint32_t> triangles; // three per triangle
};

// One mesh per item on the file's build plate, in millimetres, as placed there.
std::vector<MeshData> read3mf(const std::string& data);

// The node's surface as triangles with shared corners, placed in the scene.
MeshData tessellate3d(const Node& node);

// OBJ with a .mtl file of colours beside it. Z is up, as in STL.
void exportObj(const std::vector<NodePtr>& nodes, const std::filesystem::path& path);

// Export the visible, solid nodes, one object each, keeping names and colours.
void export3mf(const std::vector<NodePtr>& nodes, const std::filesystem::path& path);

} // namespace tf
