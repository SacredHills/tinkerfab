#pragma once
#include "core/Document.h"
#include "core/Import.h"

#include <QDialog>
#include <QPointF>
#include <QWidget>

#include <optional>

class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace tf {

class LengthBox;

// The drawing surface. Coordinates are millimetres with Y up.
class SketchCanvas : public QWidget {
    Q_OBJECT
public:
    enum class Tool { Lines, Rectangle, Circle, Curve };

    explicit SketchCanvas(QWidget* parent = nullptr);

    Tool tool = Tool::Lines;
    double grid = 1; // points snap to this, mm

    void setSpin(bool spin); // spinning shows the axis and keeps points right of it
    void undo();
    void clear();
    // Finished shapes; an unfinished line shape is closed if it has three points.
    std::vector<Outline> outlines() const;
    QPointF toScreen(const QPointF& mm) const;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    struct Shape {
        std::vector<QPointF> points; // corners, or the centre of a circle
        std::vector<bool> smooth;
        double radius = 0; // a circle when positive
        bool closed = false;
    };
    static Outline outline(const Shape& s);
    QPointF toMm(const QPointF& screen) const;
    QPointF snapped(const QPointF& screen) const;
    std::optional<std::pair<std::size_t, std::size_t>> pointAt(const QPointF& screen) const;

    std::vector<Shape> shapes_;
    std::optional<std::pair<std::size_t, std::size_t>> dragged_;
    std::optional<QPointF> dragStart_; // rectangle or circle being drawn
    std::optional<QPointF> hover_;
    QPointF offset_;   // screen position of the origin, from the centre
    QPointF panFrom_;
    double scale_ = 6; // pixels per mm
    bool spin_ = false;
};

class SketchDialog : public QDialog {
    Q_OBJECT
public:
    SketchDialog(Units units, QWidget* parent = nullptr);

    SketchCanvas& canvas() { return *canvas_; }
    // The solid, once the dialog has been accepted.
    const std::optional<Node>& result() const { return result_; }
    void accept() override;

private:
    SketchCanvas* canvas_;
    QComboBox* mode_;
    LengthBox* height_;
    QDoubleSpinBox* angle_;
    QLabel* problem_;
    std::optional<Node> result_;
};

} // namespace tf
