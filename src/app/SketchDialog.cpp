#include "app/SketchDialog.h"

#include "app/LengthBox.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

namespace tf {

namespace {
constexpr double kGrab = 9; // pixels
const QColor kLine(90, 170, 255), kPoint(240, 244, 250), kSmooth(255, 170, 40);
} // namespace

SketchCanvas::SketchCanvas(QWidget* parent) : QWidget(parent)
{
    setObjectName("canvas");
    setMinimumSize(640, 460);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
}

QPointF SketchCanvas::toScreen(const QPointF& mm) const
{
    return QPointF(width() / 2.0, height() / 2.0) + offset_ +
           QPointF(mm.x() * scale_, -mm.y() * scale_);
}

QPointF SketchCanvas::toMm(const QPointF& screen) const
{
    const QPointF d = screen - QPointF(width() / 2.0, height() / 2.0) - offset_;
    return {d.x() / scale_, -d.y() / scale_};
}

QPointF SketchCanvas::snapped(const QPointF& screen) const
{
    QPointF p = toMm(screen);
    if (grid > 0)
        p = {std::round(p.x() / grid) * grid, std::round(p.y() / grid) * grid};
    if (spin_)
        p.setX(std::max(0.0, p.x()));
    return p;
}

void SketchCanvas::setSpin(bool spin)
{
    if (spin == spin_)
        return;
    spin_ = spin;
    // Spinning keeps to the right of the line, so give that side the room.
    offset_ = spin ? QPointF(-width() * 0.3, height() * 0.2) : QPointF();
    if (spin)
        for (Shape& s : shapes_)
            for (QPointF& p : s.points)
                p.setX(std::max(s.radius, p.x()));
    update();
}

std::optional<std::pair<std::size_t, std::size_t>> SketchCanvas::pointAt(const QPointF& at) const
{
    for (std::size_t s = shapes_.size(); s-- > 0;)
        for (std::size_t i = 0; i < shapes_[s].points.size(); ++i)
            if (QLineF(toScreen(shapes_[s].points[i]), at).length() <= kGrab)
                return std::pair{s, i};
    return std::nullopt;
}

void SketchCanvas::mousePressEvent(QMouseEvent* e)
{
    const QPointF at = e->position();
    if (e->button() == Qt::MiddleButton) {
        panFrom_ = at;
        return;
    }
    const auto hit = pointAt(at);
    if (e->button() == Qt::RightButton) {
        // Corner <-> smooth curve.
        if (hit && shapes_[hit->first].radius == 0)
            shapes_[hit->first].smooth[hit->second] = !shapes_[hit->first].smooth[hit->second];
        update();
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    const bool drawing =
        !shapes_.empty() && !shapes_.back().closed && shapes_.back().radius == 0;
    if (drawing && hit && hit->first == shapes_.size() - 1 && hit->second == 0 &&
        shapes_.back().points.size() >= 3) {
        shapes_.back().closed = true;
        update();
        return;
    }
    if (hit && (!drawing || hit->first == shapes_.size() - 1)) {
        dragged_ = hit;
        return;
    }
    if (tool != Tool::Lines && tool != Tool::Curve) {
        dragStart_ = snapped(at);
        return;
    }
    if (!drawing)
        shapes_.push_back({});
    const QPointF p = snapped(at);
    if (shapes_.back().points.empty() || shapes_.back().points.back() != p) {
        shapes_.back().points.push_back(p);
        shapes_.back().smooth.push_back(tool == Tool::Curve);
    }
    update();
}

void SketchCanvas::mouseMoveEvent(QMouseEvent* e)
{
    if (e->buttons() & Qt::MiddleButton) {
        offset_ += e->position() - panFrom_;
        panFrom_ = e->position();
    }
    hover_ = snapped(e->position());
    if (dragged_ && (e->buttons() & Qt::LeftButton)) {
        Shape& s = shapes_[dragged_->first];
        QPointF p = *hover_;
        if (spin_)
            p.setX(std::max(s.radius, p.x()));
        s.points[dragged_->second] = p;
    }
    update();
}

void SketchCanvas::mouseReleaseEvent(QMouseEvent* e)
{
    dragged_.reset();
    if (e->button() != Qt::LeftButton || !dragStart_)
        return;
    const QPointF a = *dragStart_, b = snapped(e->position());
    dragStart_.reset();
    // An unfinished line shape would be left behind for good: drop it.
    if (!shapes_.empty() && !shapes_.back().closed && shapes_.back().radius == 0 &&
        shapes_.back().points.size() < 3)
        shapes_.pop_back();
    if (tool == Tool::Rectangle && std::abs(a.x() - b.x()) > 1e-6 &&
        std::abs(a.y() - b.y()) > 1e-6) {
        shapes_.push_back({{a, {b.x(), a.y()}, b, {a.x(), b.y()}}, {false, false, false, false},
                           0, true});
    } else if (tool == Tool::Circle) {
        double r = QLineF(a, b).length();
        if (spin_)
            r = std::min(r, a.x());
        if (r > 1e-6)
            shapes_.push_back({{a}, {false}, r, true});
    }
    update();
}

void SketchCanvas::wheelEvent(QWheelEvent* e)
{
    const QPointF under = toMm(e->position());
    scale_ = std::clamp(scale_ * std::pow(1.0015, e->angleDelta().y()), 0.2, 200.0);
    offset_ += e->position() - toScreen(under); // zoom about the cursor
    update();
}

void SketchCanvas::undo()
{
    if (shapes_.empty())
        return;
    Shape& last = shapes_.back();
    if (!last.closed && last.points.size() > 1) {
        last.points.pop_back();
        last.smooth.pop_back();
    } else {
        shapes_.pop_back();
    }
    update();
}

void SketchCanvas::clear()
{
    shapes_.clear();
    update();
}

Outline SketchCanvas::outline(const Shape& s)
{
    Outline out;
    auto add = [&](const QPointF& p) { out.push_back({p.x(), p.y()}); };
    if (s.radius > 0) {
        const QPointF c = s.points[0];
        const double r = s.radius, k = r * 0.5522847498;
        const QPointF quarters[4][3] = {{{r, k}, {k, r}, {0, r}},
                                        {{-k, r}, {-r, k}, {-r, 0}},
                                        {{-r, -k}, {-k, -r}, {0, -r}},
                                        {{k, -r}, {r, -k}, {r, 0}}};
        add(c + QPointF(r, 0));
        for (const auto& q : quarters)
            for (const QPointF& p : q)
                add(c + p);
        return out;
    }
    const std::size_t n = s.points.size();
    add(s.points[0]);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = (i + 1) % n;
        const QPointF a = s.points[i], b = s.points[j];
        // Smooth points follow the line through their neighbours.
        add(a + (s.smooth[i] ? (b - s.points[(i + n - 1) % n]) / 6 : (b - a) / 3));
        add(b - (s.smooth[j] ? (s.points[(j + 1) % n] - a) / 6 : (b - a) / 3));
        add(b);
    }
    return out;
}

std::vector<Outline> SketchCanvas::outlines() const
{
    std::vector<Outline> out;
    for (const Shape& s : shapes_)
        if (s.radius > 0 || s.points.size() >= 3) {
            Outline o = outline(s);
            if (spin_) // a curve may bulge a hair over the line
                for (auto& p : o)
                    p[0] = std::max(0.0, p[0]);
            out.push_back(std::move(o));
        }
    return out;
}

void SketchCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(38, 43, 50));

    // Grid: the finest spacing that stays readable.
    double step = grid > 0 ? grid : 1;
    while (step * scale_ < 9)
        step *= 5;
    const QPointF low = toMm({0.0, double(height())}), high = toMm({double(width()), 0.0});
    auto lines = [&](double from, double to, bool upright) {
        for (long long i = std::llround(std::floor(from / step)); i * step <= to; ++i) {
            p.setPen(i % 5 == 0 ? QColor(82, 92, 106) : QColor(54, 61, 71));
            const QPointF at = toScreen({i * step, i * step});
            if (upright)
                p.drawLine(QPointF(at.x(), 0), QPointF(at.x(), height()));
            else
                p.drawLine(QPointF(0, at.y()), QPointF(width(), at.y()));
        }
    };
    lines(low.x(), high.x(), true);
    lines(low.y(), high.y(), false);
    const QPointF origin = toScreen({0, 0});
    p.setPen(QPen(QColor(200, 90, 90), 1.5));
    p.drawLine(QPointF(0, origin.y()), QPointF(width(), origin.y()));
    p.setPen(QPen(spin_ ? QColor(255, 170, 40) : QColor(90, 180, 110), spin_ ? 2.5 : 1.5,
                  spin_ ? Qt::DashLine : Qt::SolidLine));
    p.drawLine(QPointF(origin.x(), 0), QPointF(origin.x(), height()));
    if (spin_) {
        p.setPen(QColor(255, 190, 90));
        p.drawText(origin + QPointF(6, -height() * 0.65), "spin line");
    }

    // Shapes, filled even-odd so holes show.
    QPainterPath fill;
    for (const Shape& s : shapes_) {
        if (s.points.empty())
            continue;
        if (s.closed) {
            const Outline o = outline(s);
            auto at = [&](std::size_t i) { return toScreen({o[i][0], o[i][1]}); };
            fill.moveTo(at(0));
            for (std::size_t i = 0; i + 3 < o.size(); i += 3)
                fill.cubicTo(at(i + 1), at(i + 2), at(i + 3));
            fill.closeSubpath();
        }
    }
    p.setPen(QPen(kLine, 2));
    p.setBrush(QColor(90, 170, 255, 60));
    p.drawPath(fill);
    for (const Shape& s : shapes_) {
        if (!s.closed && !s.points.empty()) {
            // The shape as it would be if closed now, with the pointer as its
            // next point, so curves can be seen while they are drawn.
            Shape next = s;
            if (hover_ && (tool == Tool::Lines || tool == Tool::Curve) &&
                *hover_ != s.points.back()) {
                next.points.push_back(*hover_);
                next.smooth.push_back(tool == Tool::Curve);
            }
            if (next.points.size() >= 2) {
                const Outline o = outline(next);
                auto at = [&](std::size_t i) { return toScreen({o[i][0], o[i][1]}); };
                p.setBrush(Qt::NoBrush);
                for (std::size_t i = 0, k = 1; i + 3 < o.size() && k < next.points.size();
                     i += 3, ++k) {
                    QPainterPath piece(at(i));
                    piece.cubicTo(at(i + 1), at(i + 2), at(i + 3));
                    const bool pending = k >= s.points.size(); // to the pointer
                    p.setPen(QPen(kLine, pending ? 1 : 2, pending ? Qt::DashLine : Qt::SolidLine));
                    p.drawPath(piece);
                }
            }
        }
        for (std::size_t i = 0; i < s.points.size(); ++i) {
            p.setPen(QPen(QColor(20, 24, 30), 1));
            p.setBrush(s.smooth[i] ? kSmooth : kPoint);
            p.drawEllipse(toScreen(s.points[i]), 4.5, 4.5);
        }
    }
    if (dragStart_ && hover_) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kLine, 1.5, Qt::DashLine));
        if (tool == Tool::Rectangle)
            p.drawRect(QRectF(toScreen(*dragStart_), toScreen(*hover_)).normalized());
        else {
            const double r = QLineF(*dragStart_, *hover_).length() * scale_;
            p.drawEllipse(toScreen(*dragStart_), r, r);
        }
    }
    if (hover_) {
        p.setPen(QColor(190, 200, 214));
        const double per = property("unit").toDouble();
        p.drawText(QPointF(10, height() - 10),
                   QString("%1, %2 %3")
                       .arg(hover_->x() / per, 0, 'g', 6)
                       .arg(hover_->y() / per, 0, 'g', 6)
                       .arg(property("suffix").toString()));
    }
}

SketchDialog::SketchDialog(Units units, QWidget* parent) : QDialog(parent)
{
    setObjectName("sketch");
    setWindowTitle("Sketch");
    auto* layout = new QVBoxLayout(this);

    auto* top = new QHBoxLayout;
    canvas_ = new SketchCanvas;
    canvas_->grid = units == Units::Inches ? 25.4 / 16 : units == Units::Feet ? 25.4 / 4 : 1;
    canvas_->setProperty("unit", millimetersPer(units));
    canvas_->setProperty("suffix", unitSuffix(units));
    auto* tools = new QButtonGroup(this);
    using Tool = SketchCanvas::Tool;
    const struct {
        const char *name, *label;
        Tool tool;
    } choices[] = {{"Lines", "Lines", Tool::Lines},
                   {"Curve", "Smooth curve", Tool::Curve},
                   {"Rectangle", "Rectangle", Tool::Rectangle},
                   {"Circle", "Circle", Tool::Circle}};
    for (const auto& choice : choices) {
        auto* b = new QPushButton(choice.label); // shows clearly which is chosen
        b->setAutoDefault(false);
        b->setObjectName(QString("tool%1").arg(choice.name));
        b->setCheckable(true);
        b->setChecked(choice.tool == Tool::Lines);
        tools->addButton(b, int(choice.tool));
        top->addWidget(b);
    }
    connect(tools, &QButtonGroup::idClicked, this,
            [this](int id) { canvas_->tool = SketchCanvas::Tool(id); });
    top->addSpacing(16);
    auto* undo = new QPushButton("Undo point");
    auto* clear = new QPushButton("Clear");
    for (QPushButton* b : {undo, clear}) {
        b->setAutoDefault(false);
        top->addWidget(b);
    }
    connect(undo, &QPushButton::clicked, canvas_, &SketchCanvas::undo);
    connect(clear, &QPushButton::clicked, canvas_, &SketchCanvas::clear);
    top->addStretch();
    layout->addLayout(top);

    auto* help = new QLabel("Lines or Smooth curve: click points, then click the first point to "
                            "close. Drag a point to move it; right-click it to switch between "
                            "sharp (white) and smooth (orange). A shape inside another is a hole. "
                            "Wheel zooms, middle-drag pans.");
    help->setWordWrap(true);
    layout->addWidget(help);
    layout->addWidget(canvas_, 1);

    auto* bottom = new QHBoxLayout;
    mode_ = new QComboBox;
    mode_->setObjectName("sketchMode");
    mode_->addItems({"Pull up", "Spin around"});
    height_ = new LengthBox("sketchHeight", 10);
    height_->setUnits(units);
    angle_ = new QDoubleSpinBox;
    angle_->setObjectName("sketchAngle");
    angle_->setRange(1, 360);
    angle_->setValue(360);
    angle_->setSuffix("°");
    angle_->hide();
    auto* amount = new QLabel("Height");
    bottom->addWidget(mode_);
    bottom->addWidget(amount);
    bottom->addWidget(height_);
    bottom->addWidget(angle_);
    bottom->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Create");
    connect(buttons, &QDialogButtonBox::accepted, this, &SketchDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SketchDialog::reject);
    bottom->addWidget(buttons);
    layout->addLayout(bottom);
    problem_ = new QLabel;
    problem_->setStyleSheet("color:#ff9a8a");
    problem_->hide();
    layout->addWidget(problem_);

    connect(mode_, &QComboBox::currentIndexChanged, this, [this, amount](int m) {
        canvas_->setSpin(m == 1);
        height_->setVisible(m == 0);
        angle_->setVisible(m == 1);
        amount->setText(m == 0 ? "Height" : "Angle");
    });
}

void SketchDialog::accept()
{
    const bool spin = mode_->currentIndex() == 1;
    try {
        const std::vector<Outline> outlines = canvas_->outlines();
        if (outlines.empty())
            throw GeometryError("Draw a shape first: at least three points, or a rectangle or "
                                "circle.");
        const double height = height_->mm();
        if (!spin && (height < 0.05 || height > 1e5))
            throw GeometryError("The height must be at least 0.05 mm.");
        Node n;
        n.kind = ShapeKind::Imported;
        n.name = spin ? "Spun shape" : "Sketch";
        n.color = {0.30f, 0.65f, 0.55f};
        n.model = spin ? makeRevolvedModel(outlines, angle_->value())
                       : makeExtrudedModel({outlines}, height, true);
        n.size = n.model->size;
        n.position = {0, 0, n.size.z / 2};
        result_ = std::move(n);
    } catch (const GeometryError& e) {
        problem_->setText(e.what());
        problem_->show();
        return;
    }
    QDialog::accept();
}

} // namespace tf
