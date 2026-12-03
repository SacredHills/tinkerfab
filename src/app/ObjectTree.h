#pragma once
#include "core/Document.h"

#include <QTreeWidget>

namespace tf {

class Viewport;

// Object browser: names, groups, visibility and lock toggles, ordering.
class ObjectTree : public QTreeWidget {
    Q_OBJECT
public:
    ObjectTree(Document& doc, Viewport& viewport, QWidget* parent = nullptr);
    void refresh();
    void syncSelection();

private:
    Document& doc_;
    Viewport& viewport_;
    bool refreshing_ = false;
};

} // namespace tf
