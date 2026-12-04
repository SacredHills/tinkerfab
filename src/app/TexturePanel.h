#pragma once
#include "core/Document.h"
#include "core/Textures.h"

#include <QWidget>

class QCheckBox;
class QListWidget;

namespace tf {

class LengthBox;
class Viewport;

// Ready-made grip and vent patterns to add to a part.
class TexturePanel : public QWidget {
    Q_OBJECT
public:
    TexturePanel(Document& doc, Viewport& viewport, QWidget* parent = nullptr);
    void refresh(); // follow the units and the selection
    TextureSpec spec() const;
    // Add the chosen pattern: onto the top of the selected object, or on the floor.
    void add();

private:
    void choose(int row);

    Document& doc_;
    Viewport& viewport_;
    QListWidget* types_;
    QCheckBox* fit_;
    LengthBox *width_, *depth_, *spacing_, *size_, *height_;
};

} // namespace tf
