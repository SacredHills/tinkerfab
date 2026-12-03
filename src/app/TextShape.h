#pragma once
#include "core/Node.h"

#include <QString>

namespace tf {

constexpr int kMaxTextLength = 100;

// Solid lettering resting on the ground: capitals 20 mm tall, 5 mm thick.
// Throws GeometryError if the text or font cannot be turned into a solid.
Node makeTextNode(const QString& text, const QString& family, bool bold);

// Change the words or font of a text object, keeping its letter size,
// thickness and place.
void setText(Node& node, const QString& text, const QString& family, bool bold);

// Height of a capital letter, and resizing to a new one without distorting the
// letters or changing the thickness.
double letterSize(const Node& node);
void setLetterSize(Node& node, double millimeters);

// A shape from the library palette, including "text".
Node libraryShape(const QString& libraryId);

} // namespace tf
