#pragma once
#include "core/Geometry.h"

#include <vector>

namespace tf {

// Screws, nuts and threaded holes with a 60 degree (ISO metric / Unified) thread.
// Everything is in millimetres.
struct ThreadSpec {
    enum class Type { Screw, Nut, Hole };
    enum class Head { None, Hex, Socket, Countersunk };

    Type type = Type::Screw;
    double diameter = 6;    // nominal (major) diameter of the thread
    double pitch = 1;       // distance between neighbouring turns
    double length = 20;     // threaded length; thickness for a nut
    Head head = Head::Hex;  // screws only
    double headWidth = 10;  // across the flats (hex, nut) or head diameter
    double headHeight = 4;  // not used by countersunk heads (their angle sets it)
    double gap = 0.2;       // radial room for printing, added to nuts and holes
    bool leftHand = false;

    bool operator==(const ThreadSpec&) const = default;
};

struct ThreadPreset {
    const char* name;
    double diameter, pitch, flats; // flats: width of the matching hex head
};
const std::vector<ThreadPreset>& threadPresets();

// Usual head width and height for a thread of this diameter.
void standardHead(ThreadSpec& spec, double flats);

// A new object standing on the ground. Throws GeometryError for impossible sizes.
Node makeThreadNode(const ThreadSpec& spec);
// Rebuild an object with new settings, keeping its place and its underside.
void setThread(Node& node, const ThreadSpec& spec);

} // namespace tf
