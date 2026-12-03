#pragma once
#include <QWidget>

class QLineEdit;
class QListWidget;

namespace tf {

// Searchable palette of draggable shapes.
class ShapeLibrary : public QWidget {
    Q_OBJECT
public:
    explicit ShapeLibrary(QWidget* parent = nullptr);
    QListWidget* list() const { return list_; }
    void setFilter(const QString& text);

signals:
    void shapeActivated(const QString& libraryId);

private:
    QLineEdit* search_;
    QListWidget* list_;
};

} // namespace tf
