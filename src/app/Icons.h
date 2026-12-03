#pragma once
#include "core/Geometry.h"

#include <QIcon>

namespace tf {

// Toolbar icons drawn in code, so there are no external image assets.
QIcon toolIcon(const QString& name);
// Small shaded rendering of a library shape from its real mesh.
QPixmap shapeThumbnail(const Node& node, int size);

} // namespace tf
