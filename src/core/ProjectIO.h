#pragma once
#include "core/Document.h"

namespace tf {

constexpr int kProjectVersion = 2; // 2: imported shapes

struct CameraState {
    double yaw = -65, pitch = 32, distance = 220;
    Vec3 target;
    bool orthographic = false;
};

// Native .cadproj format: versioned JSON holding the editable object tree.
std::string serializeProject(const Document& doc, const CameraState& camera);
// Loads into doc only if the whole file is valid.
Status deserializeProject(const std::string& text, Document& doc, CameraState& camera);

// Writes through a temporary file; keeps the previous version as <name>.bak.
Status saveProject(const Document& doc, const CameraState& camera,
                   const std::filesystem::path& path, bool backup = true);
Status loadProject(const std::filesystem::path& path, Document& doc, CameraState& camera);

} // namespace tf
