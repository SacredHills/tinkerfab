#include "app/Viewport.h"
#include "app/TextShape.h"

#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace tf {

namespace {

constexpr double kFov = 35.0;
constexpr double kHandleRadius = 9.0;
constexpr double kRotateRadius = 15.0; // curved arrows are bigger targets
const QColor kAxisColors[3] = {{235, 85, 85}, {80, 195, 100}, {80, 145, 250}};
const char* const kTurnNames[3] = {"Tip front/back", "Tip left/right", "Turn"};
const QColor kAccent(32, 132, 255);

QVector3D qv(const Vec3& v) { return {float(v.x), float(v.y), float(v.z)}; }

const char* const kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
uniform mat4 mvp;
uniform mat4 model;
uniform mat3 normalMatrix;
uniform vec2 offset;
out vec3 vNormal;
out vec3 vWorld;
void main() {
    vNormal = normalMatrix * normal;
    vWorld = (model * vec4(position, 1.0)).xyz;
    gl_Position = mvp * vec4(position, 1.0);
    gl_Position.xy += offset * gl_Position.w;
})";

const char* const kFragmentShader = R"(#version 330 core
in vec3 vNormal;
in vec3 vWorld;
uniform vec4 color;
uniform vec3 viewDir;
uniform int mode; // 0 flat, 1 lit, 2 hole
out vec4 fragColor;
void main() {
    if (mode == 0) { fragColor = color; return; }
    vec3 n = normalize(vNormal);
    if (dot(n, viewDir) < 0.0) n = -n;
    float key = max(dot(n, normalize(vec3(-0.4, -0.7, 0.8))), 0.0);
    float fill = max(dot(n, viewDir), 0.0);
    vec3 shaded = color.rgb * (0.42 + 0.40 * key + 0.22 * fill);
    if (mode == 2) {
        float stripe = step(0.5, fract((vWorld.x + vWorld.y + vWorld.z) / 3.0));
        shaded *= mix(0.88, 1.08, stripe);
    }
    fragColor = vec4(shaded, color.a);
})";

} // namespace

struct Viewport::Gpu {
    struct Buffers {
        QOpenGLVertexArrayObject faces, edges;
        QOpenGLBuffer faceBuffer, edgeBuffer;
        int faceCount = 0, edgeCount = 0;
    };
    QOpenGLShaderProgram program;
    Buffers sculpt; // the clay under the brush, uploaded as it changes
    std::map<std::uint64_t, std::unique_ptr<Buffers>> meshes;
    QOpenGLVertexArrayObject gridVao;
    QOpenGLBuffer gridBuffer;
    int minorCount = 0, majorCount = 0; // grid vertices; the 3 axes follow
};

Viewport::Viewport(Document& doc, QWidget* parent) : QOpenGLWidget(parent), doc_(doc)
{
    camera_.yaw = -65;
    camera_.pitch = 32;
    camera_.distance = 220;
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(400, 300);
    toastTimer_.setSingleShot(true);
    connect(&toastTimer_, &QTimer::timeout, this, [this] {
        toast_.clear();
        update();
    });
}

Viewport::~Viewport()
{
    if (gpu_ && context()) {
        makeCurrent();
        gpu_.reset();
        doneCurrent();
    }
}

void Viewport::showMessage(const QString& text)
{
    toast_ = text;
    toastTimer_.start(6000);
    emit message(text);
    update();
}

void Viewport::setSelection(const Document::Ids& ids)
{
    if (ids == selection_)
        return;
    if (sculpt_ && sculptNode_ && (ids.size() != 1 || *ids.begin() != sculptNode_->id))
        stopSculpt();
    selection_ = ids;
    closeEditor();
    if (edgeNode_ && (ids.size() != 1 || *ids.begin() != edgeNode_->id))
        stopEdgePicking();
    emit selectionChanged();
    update();
}

void Viewport::pruneSelection()
{
    if (!measured_.empty() && measuredScene_ != doc_.nodes()) {
        measured_.clear();
        hover_.reset();
    }
    // Edge numbers mean nothing once the object has changed.
    if (edgeNode_ && doc_.find(edgeNode_->id) != edgeNode_)
        stopEdgePicking();
    syncSculpt();
    Document::Ids kept;
    for (NodeId id : selection_)
        if (const auto n = doc_.find(id); n && n->visible)
            kept.insert(id);
    setSelection(kept);
}

void Viewport::setBackground(const QColor& color)
{
    if (!color.isValid())
        return;
    background_ = color;
    update();
}

// ---- camera ---------------------------------------------------------------

Vec3 Viewport::eyeDirection() const
{
    const double y = camera_.yaw * kPi / 180, p = camera_.pitch * kPi / 180;
    return {std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
}

Vec3 Viewport::upVector() const
{
    const double y = camera_.yaw * kPi / 180, p = camera_.pitch * kPi / 180;
    return {-std::sin(p) * std::cos(y), -std::sin(p) * std::sin(y), std::cos(p)};
}

Vec3 Viewport::eye() const { return camera_.target + eyeDirection() * camera_.distance; }

QMatrix4x4 Viewport::viewProjection() const
{
    const float aspect = float(std::max(width(), 1)) / float(std::max(height(), 1));
    const float nearPlane = float(std::max(camera_.distance * 0.01, 0.1));
    const float farPlane = float(camera_.distance * 20 + 2000);
    QMatrix4x4 projection;
    if (camera_.orthographic) {
        const float h = float(camera_.distance * std::tan(kFov * kPi / 360));
        projection.ortho(-h * aspect, h * aspect, -h, h, -farPlane, farPlane);
    } else {
        projection.perspective(float(kFov), aspect, nearPlane, farPlane);
    }
    QMatrix4x4 view;
    view.lookAt(qv(eye()), qv(camera_.target), qv(upVector()));
    return projection * view;
}

QPointF Viewport::project(const Vec3& world) const
{
    const QVector4D clip = viewProjection() * QVector4D(qv(world), 1);
    if (clip.w() <= 1e-6f && !camera_.orthographic)
        return {-1e6, -1e6}; // behind the camera
    return {(clip.x() / clip.w() + 1) * 0.5 * width(), (1 - clip.y() / clip.w()) * 0.5 * height()};
}

Viewport::Ray Viewport::rayAt(const QPointF& s) const
{
    const Vec3 forward = eyeDirection() * -1.0, up = upVector(), right = cross(forward, up);
    const double x = (2 * s.x() / std::max(width(), 1) - 1), y = (1 - 2 * s.y() / std::max(height(), 1));
    const double aspect = double(std::max(width(), 1)) / std::max(height(), 1);
    const double half = std::tan(kFov * kPi / 360);
    if (camera_.orthographic) {
        const Vec3 origin = eye() + right * (x * half * aspect * camera_.distance) +
                            up * (y * half * camera_.distance) - forward * 5000;
        return {origin, forward};
    }
    return {eye(), normalized(forward + right * (x * half * aspect) + up * (y * half))};
}

double Viewport::worldPerPixel(const Vec3& at) const
{
    const double depth = camera_.orthographic ? camera_.distance : length(at - eye());
    return 2 * depth * std::tan(kFov * kPi / 360) / std::max(height(), 1);
}

void Viewport::setCamera(const CameraState& c)
{
    closeEditor(); // the label it sits on is about to move
    camera_ = c;
    camera_.distance = std::clamp(camera_.distance, 2.0, 50000.0);
    camera_.pitch = std::clamp(camera_.pitch, -90.0, 90.0);
    emit cameraChanged();
    update();
}

void Viewport::setView(StandardView view)
{
    CameraState c = camera_;
    switch (view) {
    case StandardView::Home: c.yaw = -65, c.pitch = 32; break;
    case StandardView::Top: c.yaw = -90, c.pitch = 90; break;
    case StandardView::Bottom: c.yaw = -90, c.pitch = -90; break;
    case StandardView::Front: c.yaw = -90, c.pitch = 0; break;
    case StandardView::Back: c.yaw = 90, c.pitch = 0; break;
    case StandardView::Right: c.yaw = 0, c.pitch = 0; break;
    case StandardView::Left: c.yaw = 180, c.pitch = 0; break;
    }
    setCamera(c);
}

void Viewport::setOrthographic(bool on)
{
    CameraState c = camera_;
    c.orthographic = on;
    setCamera(c);
}

void Viewport::frame(bool selectionOnly)
{
    Bounds all;
    for (const auto& n : doc_.nodes())
        if (n->visible && (!selectionOnly || selection_.empty() || selection_.count(n->id)))
            all.add(worldBounds(*n));
    CameraState c = camera_;
    c.target = all.valid() ? all.center() : Vec3{};
    const double radius = all.valid() ? length(all.size()) / 2 : 60;
    c.distance = std::max(radius / std::sin(kFov * kPi / 360) * 1.2, 40.0);
    setCamera(c);
}

// ---- picking and handles --------------------------------------------------

NodeId Viewport::pick(const QPointF& screen, Vec3* hit) const
{
    const Ray ray = rayAt(screen);
    NodeId best = 0;
    double bestT = 1e300;
    for (const auto& n : doc_.nodes()) {
        if (!n->visible)
            continue;
        if (const auto t = intersectRay(*n, ray.origin, ray.dir); t && *t < bestT) {
            bestT = *t;
            best = n->id;
        }
    }
    if (best && hit)
        *hit = ray.origin + ray.dir * bestT;
    return best;
}

NodePtr Viewport::singleEditable() const
{
    if (selection_.size() != 1)
        return nullptr;
    const auto n = doc_.find(*selection_.begin());
    return n && n->visible && !n->locked ? n : nullptr;
}

std::vector<Handle> Viewport::handles() const
{
    std::vector<Handle> out;
    if (selection_.empty())
        return out;
    Bounds all;
    for (NodeId id : selection_) {
        const auto n = doc_.find(id);
        if (!n || n->locked || !n->visible)
            return {};
        const Mesh& mesh = localMesh(*n);
        const Affine a = n->transform();
        for (int corner = 0; corner < 8; ++corner)
            all.add(a.apply({corner & 1 ? mesh.bounds.max.x : mesh.bounds.min.x,
                             corner & 2 ? mesh.bounds.max.y : mesh.bounds.min.y,
                             corner & 4 ? mesh.bounds.max.z : mesh.bounds.min.z}));
    }

    const Vec3 c = all.center();
    const double px = worldPerPixel(c);
    auto add = [&](HandleType type, const Vec3& at, int sx = 0, int sy = 0, int axis = 2) {
        out.push_back({type, sx, sy, axis, project(at), false, 0});
    };
    // An arrow pointing at the camera cannot be dragged, and would sit on top
    // of the object and swallow clicks meant for it.
    const Vec3 view = eyeDirection();
    auto usable = [&](const Vec3& axis) { return std::abs(dot(axis, view)) < 0.95; };

    if (const auto n = singleEditable()) {
        const Vec3 half = dimensions(*n) * 0.5;
        const Mat3 r = rotationMatrix(n->rotation);
        auto at = [&](double x, double y, double z) {
            return n->position + r * Vec3{x * half.x, y * half.y, z * half.z};
        };
        const Vec3 local = r.inverse() * view;
        for (int sx = -1; sx <= 1; ++sx)
            for (int sy = -1; sy <= 1; ++sy)
                if (sx || sy) {
                    add(HandleType::Resize, at(sx, sy, -1), sx, sy);
                    // Behind the object unless a side it touches faces us.
                    out.back().behind = local.z > -0.05 && sx * local.x <= 0 && sy * local.y <= 0;
                }
        if (usable(r.column(2)))
            add(HandleType::Height, at(0, 0, 1));
    }
    if (usable({0, 0, 1}))
        add(HandleType::Lift, {c.x, c.y, all.max.z + 26 * px});
    // Ground arrows go on the sides facing the camera so nothing hides them.
    if (usable({1, 0, 0}))
        add(HandleType::MoveX,
            {view.x < 0 ? all.min.x - 34 * px : all.max.x + 34 * px, c.y, all.min.z});
    if (usable({0, 1, 0}))
        add(HandleType::MoveY,
            {c.x, view.y < 0 ? all.min.y - 34 * px : all.max.y + 34 * px, all.min.z});

    if (const auto n = singleEditable()) {
        const double radius = ringRadius(*n);
        const double sx = view.x < 0 ? -1 : 1, sy = view.y < 0 ? -1 : 1;
        const double k = std::sqrt(0.5);
        // Preferred spot on each ring (basis: the two axes after `axis`).
        const double preferred[3] = {std::atan2(k, sy * k), std::atan2(sx * k, k),
                                     std::atan2(sy, sx)};
        for (int axis : {2, 0, 1}) {
            Vec3 d;
            d[axis] = 1;
            if (std::abs(dot(d, view)) < 0.12)
                continue; // edge-on: a flat line that cannot be read or turned
            // Slide along the ring until clear of the other handles.
            Handle h{HandleType::Rotate, 0, 0, axis, {}, false, preferred[axis]};
            for (double offset : {0.0, 0.35, -0.35, 0.7, -0.7, 1.05, -1.05, 1.4, -1.4}) {
                const double angle = preferred[axis] + offset;
                const QPointF at = project(ringPoint(*n, axis, angle, radius));
                const bool clear = std::all_of(out.begin(), out.end(), [&](const Handle& o) {
                    return QLineF(o.screen, at).length() > 30;
                });
                if (clear || offset == 0.0) {
                    h.ringAngle = angle;
                    h.screen = at;
                }
                if (clear)
                    break;
            }
            out.push_back(h);
        }
    }
    return out;
}

// ---- rotation rings -------------------------------------------------------

double Viewport::ringRadius(const Node& node) const
{
    return length(dimensions(node) * 0.5) + 34 * worldPerPixel(node.position);
}

Vec3 Viewport::ringPoint(const Node& node, int axis, double angle, double radius) const
{
    Vec3 offset;
    offset[(axis + 1) % 3] = std::cos(angle) * radius;
    offset[(axis + 2) % 3] = std::sin(angle) * radius;
    return node.position + offset;
}

std::optional<std::pair<double, double>> Viewport::ringHit(const Node& node, int axis,
                                                           const QPointF& screen) const
{
    const Ray ray = rayAt(screen);
    Vec3 normal;
    normal[axis] = 1;
    const double denom = dot(ray.dir, normal);
    if (std::abs(denom) < 0.2)
        return std::nullopt; // too edge-on to hit reliably
    const Vec3 rel = ray.origin + ray.dir * (dot(node.position - ray.origin, normal) / denom) -
                     node.position;
    const double u = rel[(axis + 1) % 3], v = rel[(axis + 2) % 3];
    return std::make_pair(std::atan2(v, u), std::hypot(u, v) / ringRadius(node));
}

namespace {
void drawArrowHead(QPainter& p, const QPointF& tip, const QPointF& from)
{
    QPointF d = tip - from;
    const double len = std::hypot(d.x(), d.y());
    if (len < 0.5)
        return;
    d /= len;
    const QPointF side(-d.y(), d.x());
    p.drawPolygon(QPolygonF{tip + d * 8, tip + side * 5.5, tip - side * 5.5});
}
} // namespace

void Viewport::drawRotation(QPainter& p, const std::vector<Handle>& list)
{
    const bool dragging = drag_ == Drag::Handle && activeHandle_.type == HandleType::Rotate;
    const auto node = dragging ? startNode_ : singleEditable();
    if (!node)
        return;
    const double radius = ringRadius(*node);
    const int shown = dragging ? activeHandle_.axis : hoverAxis_;

    // The dial for the arrow being hovered or dragged.
    if (shown >= 0) {
        const QColor color = kAxisColors[shown];
        auto at = [&](double angle, double scale) {
            return project(ringPoint(*node, shown, angle, radius * scale));
        };
        QPolygonF ring;
        for (int i = 0; i <= 96; ++i)
            ring << at(i * kPi / 48, 1);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(color.red(), color.green(), color.blue(), 28));
        p.drawPolygon(ring);
        if (dragging && draggedDegrees_ != 0) {
            QPolygonF wedge{project(node->position)};
            const int steps = std::max(2, int(std::abs(draggedDegrees_) / 4));
            for (int i = 0; i <= steps; ++i)
                wedge << at(dragStartAngle_ + draggedDegrees_ * kPi / 180 * i / steps, 1);
            p.setBrush(QColor(color.red(), color.green(), color.blue(), 100));
            p.drawPolygon(wedge);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(color, 2));
        p.drawPolyline(ring);
        const double zero = dragging ? dragStartAngle_ : 0;
        for (int degrees = 0; degrees < 360; degrees += 15) {
            const double a = zero + degrees * kPi / 180;
            const double inner = degrees % 90 == 0 ? 0.84 : degrees % 45 == 0 ? 0.89 : 0.94;
            p.setPen(QPen(color, degrees % 45 == 0 ? 2 : 1));
            p.drawLine(at(a, inner), at(a, 1));
        }
    }

    // Curved double-headed arrows, lying in the plane they turn.
    for (const Handle& h : list) {
        if (h.type != HandleType::Rotate || (dragging && h.axis != activeHandle_.axis))
            continue;
        const bool hot = h.axis == shown;
        const double half = 22 * worldPerPixel(node->position) / radius;
        QPolygonF arc;
        for (int i = -8; i <= 8; ++i)
            arc << project(ringPoint(*node, h.axis, h.ringAngle + half * i / 8, radius));
        if (std::abs(QLineF(arc.first(), arc.last()).length()) < 6)
            continue;
        const QColor color = hot ? kAxisColors[h.axis].lighter(135) : kAxisColors[h.axis];
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(20, 22, 26, 180), hot ? 8 : 6.5, Qt::SolidLine, Qt::RoundCap));
        p.drawPolyline(arc);
        p.setPen(QPen(color, hot ? 5 : 3.5, Qt::SolidLine, Qt::RoundCap));
        p.drawPolyline(arc);
        p.setBrush(color);
        p.setPen(QPen(QColor(20, 22, 26, 180), 1));
        drawArrowHead(p, arc.last(), arc[arc.size() - 3]);
        drawArrowHead(p, arc.first(), arc[2]);
    }
}

// ---- size labels ----------------------------------------------------------

std::optional<GapMeasure> Viewport::gapBelow() const
{
    const auto n = singleEditable();
    if (!n)
        return std::nullopt;
    const Bounds b = worldBounds(*n);
    double level = 0;
    bool underHole = false;
    if (n->hole)
        for (const auto& other : doc_.nodes()) {
            if (other->hole || !other->visible || other->id == n->id)
                continue;
            const Bounds s = worldBounds(*other);
            bool overlaps = true;
            for (int k = 0; k < 3; ++k)
                overlaps &= b.min[k] < s.max[k] - 1e-6 && b.max[k] > s.min[k] + 1e-6;
            if (overlaps) {
                level = underHole ? std::min(level, s.min.z) : s.min.z;
                underHole = true;
            }
        }
    const double gap = b.min.z - level;
    if (!underHole && std::abs(gap) < 1e-3)
        return std::nullopt; // resting on the floor: nothing to say
    // On the corner nearest the camera.
    const Vec3 eye = eyeDirection();
    const double x = eye.x < 0 ? b.min.x : b.max.x, y = eye.y < 0 ? b.min.y : b.max.y;
    return GapMeasure{{x, y, level}, {x, y, b.min.z}, gap, underHole};
}

std::vector<DimensionLabel> Viewport::dimensionLabels() const
{
    std::vector<DimensionLabel> out;
    const auto single = singleEditable();
    if (!single)
        return out;
    const Vec3 dim = dimensions(*single), half = dim * 0.5;
    const Mat3 r = rotationMatrix(single->rotation);
    const Vec3 toEye = r.inverse() * eyeDirection();
    const double sx = toEye.x < 0 ? -1 : 1, sy = toEye.y < 0 ? -1 : 1;
    const double unit = millimetersPer(doc_.units);
    const QPointF middle = project(single->position);
    const auto taken = handles();

    auto makeRect = [this](const QString& text) {
        QRectF rect = fontMetrics().boundingRect(text);
        rect.adjust(-8, -5, 8, 5);
        return rect;
    };
    auto keepInside = [this](QRectF& rect) { // off screen it could not be clicked
        rect.moveLeft(std::clamp(rect.left(), 4.0, std::max(4.0, width() - rect.width() - 4)));
        rect.moveTop(std::clamp(rect.top(), 4.0, std::max(4.0, height() - rect.height() - 4)));
    };
    auto blocked = [&](const QRectF& rect, double margin) {
        const QRectF clear = rect.adjusted(-margin, -margin, margin, margin);
        return std::any_of(taken.begin(), taken.end(),
                           [&](const Handle& h) { return clear.contains(h.screen); }) ||
               std::any_of(out.begin(), out.end(), [&](const DimensionLabel& other) {
                   return rect.intersects(other.rect);
               });
    };
    auto number = [&](double mm) {
        return QString("%1 %2")
            .arg(std::round(mm / unit * 1000) / 1000)
            .arg(unitSuffix(doc_.units));
    };

    // Height sits right beside the top handle that changes it.
    for (const Handle& h : taken) {
        if (h.type != HandleType::Height)
            continue;
        const QString text = "Height " + number(dim.z);
        QRectF rect = makeRect(text);
        // Closest free spot: right of the handle, above the lift arrow, left.
        const double side = rect.width() / 2 + 14;
        const QPointF spots[] = {{side, 0}, {0, -52}, {-side, 0}, {side, -30},
                                 {-side, -30}, {0, -78}, {0, 30}};
        for (const QPointF& spot : spots) {
            rect.moveCenter(h.screen + spot);
            keepInside(rect);
            if (!blocked(rect, 4))
                break;
        }
        out.push_back({2, rect, text});
    }

    // Width and depth sit outside the bottom edges they measure.
    const Vec3 anchors[2] = {{half.x * 0.5, sy * half.y, -half.z},
                             {sx * half.x, half.y * 0.5, -half.z}};
    for (int axis = 0; axis < 2; ++axis) {
        const QString text = number(dim[axis]);
        const QPointF at = project(single->position + r * anchors[axis]);
        QPointF away = at - middle;
        const double len = std::hypot(away.x(), away.y());
        away = len > 1 ? away / len : QPointF(0, 1);
        QRectF rect = makeRect(text);
        // Move outwards until no handle or other label is underneath.
        for (int step = 0; step < 12; ++step) {
            rect.moveCenter(at + away * (36.0 + step * 14));
            keepInside(rect);
            if (!blocked(rect, 10))
                break;
        }
        out.push_back({axis, rect, text});
    }

    if (const auto gap = gapBelow()) {
        // A hole that goes right through leaves nothing, not a negative amount.
        const double shown = gap->underHole ? std::max(0.0, gap->mm) : gap->mm;
        const QString text = (gap->underHole ? "Under hole " : "Above floor ") + number(shown);
        const QPointF at = (project(gap->from) + project(gap->to)) / 2;
        const double outwards = at.x() < middle.x() ? -1 : 1;
        QRectF rect = makeRect(text);
        for (int step = 0; step < 12; ++step) {
            rect.moveCenter(at + QPointF(outwards * (rect.width() / 2 + 12 + step * 14), 0));
            keepInside(rect);
            if (!blocked(rect, 6))
                break;
        }
        out.push_back({kGapLabel, rect, text});
    }
    return out;
}

void Viewport::editDimension(int axis)
{
    closeEditor();
    for (const DimensionLabel& label : dimensionLabels()) {
        if (label.axis != axis)
            continue;
        editorAxis_ = axis;
        editorRotates_ = false;
        editorNode_ = *selection_.begin();
        // Some labels carry words in front of their number.
        const QString value = axis == 2           ? label.text.section(' ', 1)
                              : axis == kGapLabel ? label.text.section(' ', 2)
                                                  : label.text;
        // Select just the number, so typing keeps the unit.
        openEditor(label.rect.center(), value, int(value.indexOf(' ')));
    }
}

void Viewport::editAngle(int axis)
{
    closeEditor();
    for (const Handle& h : handles())
        if (h.type == HandleType::Rotate && h.axis == axis) {
            editorAxis_ = axis;
            editorRotates_ = true;
            editorNode_ = *selection_.begin();
            openEditor(h.screen, QString::fromUtf8("45\u00b0"), 2);
            showMessage(QString("%1: type the degrees to turn, then press Enter.")
                            .arg(kTurnNames[axis]));
        }
}

void Viewport::openEditor(const QPointF& at, const QString& text, int selectLength)
{
    if (!editor_) {
        editor_ = new QLineEdit(this);
        editor_->setAlignment(Qt::AlignCenter);
        editor_->installEventFilter(this);
        connect(editor_, &QLineEdit::returnPressed, this, [this] { applyTypedDimension(); });
    }
    QRectF box(0, 0, std::max(fontMetrics().horizontalAdvance(text) + 44, 90), 28);
    box.moveCenter(at);
    box.moveLeft(std::clamp(box.left(), 4.0, std::max(4.0, width() - box.width() - 4)));
    box.moveTop(std::clamp(box.top(), 4.0, std::max(4.0, height() - box.height() - 4)));
    editor_->setGeometry(box.toRect());
    editor_->setText(text);
    editor_->setSelection(0, selectLength);
    editor_->show();
    editor_->setFocus();
}

void Viewport::closeEditor()
{
    if (editor_ && !editor_->isHidden()) {
        const bool focused = editor_->hasFocus();
        editor_->hide();
        if (focused)
            setFocus();
    }
}

void Viewport::applyTypedDimension()
{
    QString text = editor_->text().trimmed().toLower();
    text.replace(',', '.');
    if (editorRotates_) {
        text.remove(QChar(0x00B0));
        bool number = false;
        const double degrees = text.trimmed().toDouble(&number);
        const int about = editorAxis_;
        const NodeId target = editorNode_;
        closeEditor();
        if (!number)
            showMessage("Type a number of degrees, for example 45 or -90.");
        else
            applyEdit({target}, [&](Node& n) {
                n.rotation = eulerFromMatrix(axisRotation(about, degrees) *
                                             rotationMatrix(n.rotation));
            });
        return;
    }
    double unit = millimetersPer(doc_.units);
    // A typed unit wins over the display unit: "1in", "25 mm".
    const std::pair<const char*, double> suffixes[] = {
        {"mm", 1}, {"cm", 10}, {"in", 25.4}, {"ft", 304.8}, {"\"", 25.4}, {"'", 304.8}};
    for (const auto& [suffix, size] : suffixes)
        if (text.endsWith(suffix)) {
            text.chop(int(qstrlen(suffix)));
            unit = size;
            break;
        }
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    const int axis = editorAxis_;
    const NodeId id = editorNode_;
    closeEditor();
    if (!ok) {
        showMessage("Type a number, for example 25 or 1.5in.");
        return;
    }
    if (axis == kGapLabel) { // move up or down until the space is as typed
        const auto gap = gapBelow();
        if (gap && singleEditable()->id == id) {
            const double rise = value * unit - gap->mm;
            applyEdit({id}, [&](Node& n) { n.position.z += rise; });
        }
        return;
    }
    const bool uniform = lockProportions;
    applyEdit({id}, [&](Node& n) { resizeOnFloor(n, axis, value * unit, uniform); });
}

bool Viewport::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == editor_) {
        const bool escape = (event->type() == QEvent::KeyPress ||
                             event->type() == QEvent::ShortcutOverride) &&
                            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape;
        if (escape) {
            closeEditor();
            event->accept();
            return true;
        }
        if (event->type() == QEvent::FocusOut)
            editor_->hide();
    }
    return QOpenGLWidget::eventFilter(watched, event);
}

// ---- editing --------------------------------------------------------------

double Viewport::snapped(double v) const
{
    return doc_.snapStep > 0 ? std::round(v / doc_.snapStep) * doc_.snapStep : v;
}

void Viewport::applyEdit(const Document::Ids& ids, const std::function<void(Node&)>& change)
{
    const Status s = doc_.edit(ids, change);
    if (!s)
        showMessage(QString::fromStdString(s.message));
}

namespace {
// Parameter along the line p + t*d closest to the ray.
std::optional<double> lineParameter(const Vec3& p, const Vec3& d, const Vec3& origin,
                                    const Vec3& dir)
{
    const Vec3 w = p - origin;
    const double b = dot(d, dir), denom = dot(d, d) * dot(dir, dir) - b * b;
    if (denom < 1e-6)
        return std::nullopt;
    return (b * dot(dir, w) - dot(dir, dir) * dot(d, w)) / denom;
}

std::optional<Vec3> planeHit(const Vec3& origin, const Vec3& dir, const Vec3& point,
                             const Vec3& normal)
{
    const double denom = dot(dir, normal);
    if (std::abs(denom) < 0.05)
        return std::nullopt;
    return origin + dir * (dot(point - origin, normal) / denom);
}
} // namespace

// ---- snapping and measuring ------------------------------------------------

void Viewport::rememberBounds()
{
    startBounds_ = {};
    otherBounds_.clear();
    for (const auto& n : doc_.nodes()) {
        if (!n->visible)
            continue;
        const Bounds b = worldBounds(*n);
        if (startPositions_.count(n->id)) {
            startBounds_.add(b.min);
            startBounds_.add(b.max);
        } else if (!selection_.count(n->id)) {
            otherBounds_.push_back(b);
        }
    }
}

double Viewport::snappedDelta(double delta, int axis, bool objects, double tolerance)
{
    if (objects && startBounds_.valid()) {
        Bounds moved = startBounds_;
        moved.min[axis] += delta;
        moved.max[axis] += delta;
        if (const auto s = alignSnap(moved, otherBounds_, axis, tolerance)) {
            // The guide runs along another axis, past both objects.
            const int along = axis == 0 ? 1 : 0;
            SnapGuide g;
            g.from[axis] = g.to[axis] = s->value;
            g.from[along] = std::min(moved.min[along], s->other.min[along]);
            g.to[along] = std::max(moved.max[along], s->other.max[along]);
            const int third = 3 - axis - along;
            g.from[third] = g.to[third] =
                third == 2 ? startBounds_.min.z : startBounds_.center()[third];
            guides_.push_back(g);
            return delta + s->shift;
        }
    }
    return snapped(delta);
}

void Viewport::setCutPlane(std::optional<std::pair<int, double>> plane)
{
    cutPlane_ = plane;
    update();
}

void Viewport::startEdgePicking(NodeId id)
{
    const NodePtr node = doc_.find(id);
    if (!node || node->locked)
        throw GeometryError("Unlock the object before changing its edges.");
    auto lines = sharpEdges(*node);
    if (lines.empty())
        throw GeometryError("This shape has no sharp edges.");
    setMeasuring(false);
    stopSculpt();
    finishDrag(true);
    closeEditor();
    edgeNode_ = node;
    edgeLines_ = std::move(lines);
    picked_.clear();
    hoverEdge_ = 0;
    hoverAxis_ = -1;
    setCursor(Qt::PointingHandCursor);
    emit edgesChanged();
    update();
}

void Viewport::stopEdgePicking()
{
    if (!edgeNode_)
        return;
    edgeNode_.reset();
    edgeLines_.clear();
    picked_.clear();
    setCursor(Qt::ArrowCursor);
    emit edgesChanged();
    update();
}

void Viewport::pickAllEdges()
{
    for (const EdgeLine& e : edgeLines_)
        picked_.insert(e.index);
    emit edgesChanged();
    update();
}

int Viewport::edgeAt(const QPointF& screen) const
{
    // Of the edges under the cursor, the nearest to the eye wins.
    const Vec3 towards = eyeDirection();
    int best = 0;
    double bestScore = 1e18;
    for (const EdgeLine& e : edgeLines_)
        for (std::size_t i = 1; i < e.points.size(); ++i) {
            const QPointF a = project(e.points[i - 1]), b = project(e.points[i]), d = b - a;
            const double len = QPointF::dotProduct(d, d);
            const double t =
                len > 0 ? std::clamp(QPointF::dotProduct(screen - a, d) / len, 0.0, 1.0) : 0;
            const double away = QLineF(screen, a + d * t).length();
            if (away > 9)
                continue;
            const Vec3 at = e.points[i - 1] + (e.points[i] - e.points[i - 1]) * t;
            const double depth = -dot(at - camera_.target, towards);
            // A few pixels of aim count for more than any difference in depth.
            const double score = std::floor(away / 4) * 1e9 + depth;
            if (score < bestScore) {
                bestScore = score;
                best = e.index;
            }
        }
    return best;
}

void Viewport::drawEdgePicking(QPainter& p)
{
    p.setBrush(Qt::NoBrush);
    for (const EdgeLine& e : edgeLines_) {
        const bool picked = picked_.count(e.index) > 0, hover = e.index == hoverEdge_;
        QPolygonF line;
        for (const Vec3& v : e.points)
            line << project(v);
        const QColor colour = picked  ? QColor(255, 170, 40)
                              : hover ? QColor(255, 255, 255)
                                      : QColor(90, 220, 255, 150);
        p.setPen(QPen(colour, picked ? 4.5 : hover ? 3.5 : 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawPolyline(line);
    }
}

void Viewport::startSculpt(NodeId id)
{
    const NodePtr node = doc_.find(id);
    if (!node || !node->clay || node->locked || !node->visible)
        throw GeometryError("Select one clay object. Use Blend into clay to make one.");
    setMeasuring(false);
    stopEdgePicking();
    finishDrag(true);
    closeEditor();
    auto session = std::make_unique<ClaySculpt>(clayOf(*node));
    sculpt_ = std::move(session);
    sculptNode_ = node;
    mirrorX_ = node->position.x;
    sculpt_->setMirror(sculptSettings_.mirror ? std::optional(mirrorX_) : std::nullopt);
    sculpt_->setAddDetail(sculptSettings_.addDetail);
    stroking_ = false;
    sculptDirty_ = true;
    brushAt_.reset();
    hoverAxis_ = -1;
    setCursor(Qt::CrossCursor);
    emit sculptChanged();
    update();
}

void Viewport::stopSculpt()
{
    if (!sculpt_)
        return;
    sculptRelease(true);
    sculpt_.reset();
    sculptNode_.reset();
    brushAt_.reset();
    setCursor(Qt::ArrowCursor);
    emit sculptChanged();
    update();
}

void Viewport::setSculptSettings(const SculptSettings& s)
{
    sculptSettings_ = s;
    if (sculpt_) {
        sculpt_->setMirror(s.mirror ? std::optional(mirrorX_) : std::nullopt);
        sculpt_->setAddDetail(s.addDetail);
    }
    update();
}

std::optional<ClaySculpt::Hit> Viewport::sculptHit(const QPointF& screen) const
{
    const Ray ray = rayAt(screen);
    return sculpt_->raycast(ray.origin, ray.dir);
}

void Viewport::sculptPress(const QPointF& screen, Qt::KeyboardModifiers keys)
{
    const auto hit = sculptHit(screen);
    if (!hit)
        return;
    strokeBrush_ = sculptSettings_.brush;
    if (keys & Qt::ShiftModifier)
        strokeBrush_ = Brush::Smooth;
    else if (keys & Qt::ControlModifier) {
        if (strokeBrush_ == Brush::Pull)
            strokeBrush_ = Brush::Push;
        else if (strokeBrush_ == Brush::Push)
            strokeBrush_ = Brush::Pull;
        else if (strokeBrush_ == Brush::Crease)
            strokeBrush_ = Brush::Ridge;
    }
    stroking_ = true;
    strokeChanged_ = false;
    lastDab_ = screen;
    brushAt_ = hit;
    if (strokeBrush_ == Brush::Grab) {
        grabFrom_ = hit->point;
        sculpt_->beginGrab(hit->point, sculptSettings_.radius);
    } else {
        sculpt_->dab(strokeBrush_, hit->point, sculptSettings_.radius, sculptSettings_.strength);
        strokeChanged_ = sculptDirty_ = true;
    }
    update();
}

void Viewport::sculptMove(const QPointF& screen)
{
    if (!stroking_) {
        brushAt_ = sculptHit(screen);
    } else if (strokeBrush_ == Brush::Grab) {
        // Drag in the plane facing the eye, through where hold was taken.
        const Ray ray = rayAt(screen);
        if (const auto to = planeHit(ray.origin, ray.dir, grabFrom_, eyeDirection())) {
            sculpt_->grab(*to - grabFrom_);
            brushAt_ = ClaySculpt::Hit{*to, brushAt_ ? brushAt_->normal : Vec3{0, 0, 1}, 0};
            strokeChanged_ = sculptDirty_ = true;
        }
    } else {
        // Touches spaced evenly along the way, however fast the mouse went.
        const double spacing =
            std::max(3.0, 0.25 * sculptSettings_.radius / worldPerPixel(camera_.target));
        const QLineF path(lastDab_, screen);
        const int steps = std::min(int(path.length() / spacing), 60);
        for (int i = 1; i <= steps; ++i) {
            const QPointF at = path.pointAt(double(i) / steps);
            if (const auto hit = sculptHit(at)) {
                sculpt_->dab(strokeBrush_, hit->point, sculptSettings_.radius,
                             sculptSettings_.strength);
                strokeChanged_ = sculptDirty_ = true;
            }
        }
        if (steps > 0)
            lastDab_ = screen;
        brushAt_ = sculptHit(screen);
    }
    update();
}

void Viewport::sculptRelease(bool keep)
{
    if (!stroking_)
        return;
    stroking_ = false;
    if (strokeBrush_ == Brush::Grab) {
        sculpt_->endGrab();
        sculptDirty_ = true;
    }
    if (sculpt_->full())
        emit message("This clay is as detailed as it can get.");
    if (!strokeChanged_ || !sculptNode_)
        return;
    const NodeId id = sculptNode_->id;
    if (keep) {
        // One undo step per stroke.
        const ClayMesh& skin = sculpt_->mesh();
        committingStroke_ = true;
        const Status s = doc_.edit({id}, [&](Node& n) { setClay(n, skin); });
        committingStroke_ = false;
        if (s) {
            sculptNode_ = doc_.find(id);
            return;
        }
        emit message(QString::fromStdString(s.message));
    }
    sculptNode_.reset(); // reload what the document holds
    syncSculpt();
}

void Viewport::syncSculpt()
{
    if (!sculpt_ || committingStroke_)
        return;
    const NodeId id = sculptNode_ ? sculptNode_->id
                      : selection_.size() == 1 ? *selection_.begin()
                                               : 0;
    const NodePtr node = id ? doc_.find(id) : nullptr;
    if (node && node == sculptNode_)
        return;
    stroking_ = false;
    if (!node || !node->clay || node->locked || !node->visible) {
        sculptNode_.reset();
        stopSculpt();
        return;
    }
    sculptNode_ = node;
    sculpt_ = std::make_unique<ClaySculpt>(clayOf(*node));
    sculpt_->setMirror(sculptSettings_.mirror ? std::optional(mirrorX_) : std::nullopt);
    sculpt_->setAddDetail(sculptSettings_.addDetail);
    brushAt_.reset();
    sculptDirty_ = true;
}

void Viewport::drawBrush(QPainter& p)
{
    if (!brushAt_)
        return;
    const double r = sculptSettings_.radius;
    auto ring = [&](Vec3 centre, Vec3 normal, const QColor& colour) {
        const Vec3 a = normalized(cross(normal, std::abs(normal.z) < 0.9 ? Vec3{0, 0, 1}
                                                                        : Vec3{1, 0, 0}));
        const Vec3 b = cross(normal, a);
        QPolygonF line;
        for (int i = 0; i <= 48; ++i) {
            const double t = 2 * kPi * i / 48;
            line << project(centre + a * (r * std::cos(t)) + b * (r * std::sin(t)));
        }
        p.setPen(QPen(QColor(20, 22, 26, 200), 3.5));
        p.drawPolyline(line);
        p.setPen(QPen(colour, 1.6));
        p.drawPolyline(line);
    };
    p.setBrush(Qt::NoBrush);
    ring(brushAt_->point, brushAt_->normal, QColor(255, 255, 255));
    if (sculptSettings_.mirror) {
        Vec3 c = brushAt_->point, n = brushAt_->normal;
        c.x = 2 * mirrorX_ - c.x;
        n.x = -n.x;
        ring(c, n, QColor(255, 170, 40));
    }
}

void Viewport::setMeasuring(bool on)
{
    if (on == measuring_)
        return;
    if (on) {
        stopEdgePicking();
        stopSculpt();
    }
    finishDrag(true);
    closeEditor();
    measuring_ = on;
    measured_.clear();
    hover_.reset();
    hoverAxis_ = -1;
    setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    if (on)
        showMessage("Measure: click two points. Esc to finish.");
    emit measuringChanged(on);
    update();
}

MeasurePoint Viewport::snapAt(const QPointF& screen) const
{
    struct Candidate {
        double score;
        SnapPoint point;
    };
    static const char* const names[] = {"Corner", "Centre", "Midpoint", "Face centre"};
    static const double preference[] = {4, 3, 1, 0}; // pixels of head start
    std::vector<Candidate> near;
    for (const auto& n : doc_.nodes()) {
        if (!n->visible)
            continue;
        const Mesh& mesh = localMesh(*n);
        auto it = outlineCache_.find(mesh.serial);
        if (it == outlineCache_.end())
            it = outlineCache_.emplace(mesh.serial, outlinePoints(mesh)).first;
        for (const SnapPoint& p : placedPoints(*n, it->second)) {
            const double distance = QLineF(project(p.position), screen).length();
            if (distance <= 12)
                near.push_back({distance - preference[int(p.kind)], p});
        }
    }
    std::sort(near.begin(), near.end(),
              [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
    for (size_t i = 0; i < near.size() && i < 40; ++i) {
        // Skip points hidden behind something.
        const Vec3 at = near[i].point.position;
        const QPointF on = project(at);
        const Ray ray = rayAt(on);
        Vec3 hit;
        if (pick(on, &hit) &&
            dot(hit - ray.origin, ray.dir) <
                dot(at - ray.origin, ray.dir) - std::max(0.05, 3 * worldPerPixel(at)))
            continue;
        return {at, names[int(near[i].point.kind)]};
    }
    Vec3 hit;
    if (pick(screen, &hit))
        return {hit, "Surface"};
    const Ray ray = rayAt(screen);
    if (const auto ground = planeHit(ray.origin, ray.dir, {}, {0, 0, 1}))
        return {{snapped(ground->x), snapped(ground->y), 0}, "Grid"};
    return {camera_.target, "Grid"};
}

std::optional<double> Viewport::measuredDistance() const
{
    if (measured_.size() != 2)
        return std::nullopt;
    return length(measured_[1].position - measured_[0].position);
}

QString Viewport::lengthText(double mm) const
{
    double v = mm / millimetersPer(doc_.units);
    v = std::round(v * 1e4) / 1e4;
    return QString::number(v == 0 ? 0 : v, 'g', 7);
}

void Viewport::applyMove(const QPointF& pos, Qt::KeyboardModifiers modifiers)
{
    const Ray ray = rayAt(pos);
    // Slide on the horizontal plane; in side views use the screen plane instead.
    const Vec3 normal = std::abs(eyeDirection().z) > 0.12 ? Vec3{0, 0, 1} : eyeDirection();
    const auto hit = planeHit(ray.origin, ray.dir, grabPoint_, normal);
    if (!hit)
        return;
    Vec3 delta = *hit - grabPoint_;
    const bool objects = snapObjects && !(modifiers & Qt::AltModifier);
    const double tolerance = 8 * worldPerPixel(grabPoint_);
    guides_.clear();
    for (int i = 0; i < 3; ++i)
        delta[i] = snappedDelta(delta[i], i, objects && std::abs(normal[i]) < 0.9, tolerance);
    applyEdit(selection_, [&](Node& n) {
        if (const auto it = startPositions_.find(n.id); it != startPositions_.end())
            n.position = it->second + delta;
    });
    const double unit = millimetersPer(doc_.units);
    dragLabel_ = QString("Δ %1, %2 %3")
                     .arg(delta.x / unit, 0, 'g', 5)
                     .arg(delta.y / unit, 0, 'g', 5)
                     .arg(unitSuffix(doc_.units));
}

void Viewport::applyHandle(const QPointF& pos, Qt::KeyboardModifiers modifiers)
{
    const Handle& h = activeHandle_;
    const Ray ray = rayAt(pos);
    const double unit = millimetersPer(doc_.units);

    if (h.type == HandleType::Lift || h.type == HandleType::MoveX || h.type == HandleType::MoveY) {
        const int axis = h.type == HandleType::MoveX ? 0 : h.type == HandleType::MoveY ? 1 : 2;
        Vec3 d;
        d[axis] = 1;
        const auto t = lineParameter(grabPoint_, d, ray.origin, ray.dir);
        if (!t)
            return;
        guides_.clear();
        const double delta =
            snappedDelta(*t - startParameter_, axis,
                         snapObjects && !(modifiers & Qt::AltModifier),
                         8 * worldPerPixel(grabPoint_));
        applyEdit(selection_, [&](Node& n) {
            if (const auto it = startPositions_.find(n.id); it != startPositions_.end())
                n.position = it->second + d * delta;
        });
        dragLabel_ = QString("%1 %2 %3")
                         .arg(QChar("XYZ"[axis]))
                         .arg(delta / unit, 0, 'g', 5)
                         .arg(unitSuffix(doc_.units));
        return;
    }
    if (!startNode_)
        return;
    const Node& start = *startNode_;

    if (h.type == HandleType::Rotate) {
        if ((pos - pressPos_).manhattanLength() < 4 && draggedDegrees_ == 0)
            return; // still a click, which opens the angle box
        double degrees = 0, outward = 1;
        const auto now = ringHit(start, h.axis, pos);
        if (now && ringHit(start, h.axis, pressPos_)) {
            degrees = std::remainder((now->first - dragStartAngle_) * 180 / kPi, 360.0);
            outward = now->second;
        } else { // nearly edge-on: follow the cursor around the centre instead
            const QPointF center = project(start.position);
            auto angle = [&](const QPointF& p) {
                return std::atan2(center.y() - p.y(), p.x() - center.x()) * 180 / kPi;
            };
            degrees = std::remainder(angle(pos) - angle(pressPos_), 360.0);
            Vec3 axis;
            axis[h.axis] = 1;
            if (dot(axis, eyeDirection()) < 0)
                degrees = -degrees;
        }
        // 15° steps near the dial; pull further out (or hold Ctrl) for 1° steps.
        const bool fine = modifiers & Qt::ControlModifier || doc_.snapStep <= 0 || outward > 1.2;
        const double step = fine ? 1.0 : 15.0;
        degrees = std::round(degrees / step) * step;
        draggedDegrees_ = degrees == 0 ? 0 : degrees;
        const Mat3 rotation = axisRotation(h.axis, degrees) * rotationMatrix(start.rotation);
        applyEdit({start.id}, [&](Node& n) {
            n.rotation = degrees == 0 ? start.rotation : eulerFromMatrix(rotation);
        });
        dragLabel_ = QString::fromUtf8("%1 %2\u00b0%3")
                         .arg(kTurnNames[h.axis])
                         .arg(draggedDegrees_)
                         .arg(fine ? QString() : QString::fromUtf8("  (drag outward for 1\u00b0 steps)"));
        return;
    }

    const Mat3 r = rotationMatrix(start.rotation);
    const Vec3 dim0 = dimensions(start);
    Vec3 dim = dim0;
    const bool uniform = lockProportions || (modifiers & Qt::ShiftModifier);
    const int signs[3] = {h.sx, h.sy, h.type == HandleType::Height ? 1 : 0};
    const double minimum = std::max(doc_.snapStep, 0.1);

    if (h.type == HandleType::Height) {
        const auto t = lineParameter(grabPoint_, r.column(2), ray.origin, ray.dir);
        if (!t)
            return;
        dim.z = std::max(snapped(dim0.z + *t - startParameter_), minimum);
    } else {
        const auto hit = planeHit(ray.origin, ray.dir, grabPoint_, r.column(2));
        if (!hit)
            return;
        const Vec3 moved = *hit - grabPoint_;
        for (int i = 0; i < 2; ++i)
            if (signs[i])
                dim[i] = std::max(snapped(dim0[i] + signs[i] * dot(moved, r.column(i))), minimum);
    }
    if (uniform) {
        double factor = 1;
        for (int i = 0; i < 3; ++i)
            if (signs[i] && std::abs(dim[i] / dim0[i] - 1) > std::abs(factor - 1))
                factor = dim[i] / dim0[i];
        dim = dim0 * factor;
    }

    // Keep the opposite side (and the bottom) where it was.
    Vec3 shift;
    for (int i = 0; i < 2; ++i)
        shift[i] = signs[i] * (dim[i] - dim0[i]) / 2;
    shift.z = (dim.z - dim0.z) / 2;
    applyEdit({start.id}, [&](Node& n) {
        n.size = start.size;
        n.scale = start.scale;
        for (int i = 0; i < 3; ++i)
            if (std::abs(dim[i] - dim0[i]) > 1e-9)
                setDimension(n, i, dim[i]);
        n.position = start.position + r * shift;
    });
    dragLabel_ = QString("%1 × %2 × %3 %4")
                     .arg(dim.x / unit, 0, 'g', 5)
                     .arg(dim.y / unit, 0, 'g', 5)
                     .arg(dim.z / unit, 0, 'g', 5)
                     .arg(unitSuffix(doc_.units));
}

void Viewport::finishDrag(bool cancel)
{
    if (drag_ == Drag::Move || drag_ == Drag::Handle) {
        if (cancel)
            doc_.cancelInteraction();
        else
            doc_.endInteraction();
    }
    drag_ = Drag::None;
    startNode_.reset();
    startPositions_.clear();
    guides_.clear();
    dragLabel_.clear();
    update();
}

void Viewport::mousePressEvent(QMouseEvent* e)
{
    if (drag_ != Drag::None)
        return;
    pressPos_ = lastPos_ = e->position();

    if (e->button() == Qt::MiddleButton ||
        (e->button() == Qt::RightButton && e->modifiers() & Qt::ShiftModifier)) {
        drag_ = Drag::Pan;
        return;
    }
    if (e->button() == Qt::RightButton) {
        drag_ = Drag::Orbit;
        return;
    }
    closeEditor();
    if (e->button() != Qt::LeftButton || clickNavCube(pressPos_))
        return;
    if (sculpt_) {
        sculptPress(pressPos_, e->modifiers());
        if (!stroking_)
            drag_ = Drag::Orbit; // off the clay, the left button turns the view
        return;
    }
    if (edgeNode_) {
        if (const int edge = edgeAt(pressPos_)) {
            if (!picked_.erase(edge))
                picked_.insert(edge);
            emit edgesChanged();
            update();
        }
        return;
    }
    if (measuring_) {
        if (measured_.size() == 2)
            measured_.clear();
        measured_.push_back(snapAt(pressPos_));
        measuredScene_ = doc_.nodes();
        if (const auto d = measuredDistance())
            showMessage(QString("Distance %1 %2. Click to measure again, Esc to finish.")
                            .arg(lengthText(*d), unitSuffix(doc_.units)));
        update();
        return;
    }
    for (const DimensionLabel& label : dimensionLabels())
        if (label.rect.contains(pressPos_)) {
            editDimension(label.axis);
            return;
        }

    auto remember = [this] {
        startPositions_.clear();
        for (NodeId id : selection_)
            if (const auto n = doc_.find(id); n && !n->locked)
                startPositions_[id] = n->position;
    };

    const auto list = handles();
    // Compare distances relative to each handle's own target size.
    auto reach = [&](const Handle& h) {
        return QLineF(h.screen, pressPos_).length() /
               (h.type == HandleType::Rotate ? kRotateRadius : kHandleRadius);
    };
    const auto nearest = std::min_element(list.begin(), list.end(), [&](auto& a, auto& b) {
        return reach(a) < reach(b);
    });
    if (nearest != list.end() && reach(*nearest) <= 1) {
        const Handle h = *nearest;
        activeHandle_ = h;
        startNode_ = singleEditable();
        remember();
        rememberBounds();
        draggedDegrees_ = 0;
        if (h.type == HandleType::Rotate) {
            const auto hit = ringHit(*startNode_, h.axis, pressPos_);
            dragStartAngle_ = hit ? hit->first : h.ringAngle;
        }
        const Ray ray = rayAt(pressPos_);
        const Mat3 r = startNode_ ? rotationMatrix(startNode_->rotation) : Mat3{};
        if (h.type == HandleType::Resize) {
            const Vec3 half = dimensions(*startNode_) * 0.5;
            const Vec3 corner = startNode_->position +
                                r * Vec3{h.sx * half.x, h.sy * half.y, -half.z};
            const auto hit = planeHit(ray.origin, ray.dir, corner, r.column(2));
            if (!hit)
                return;
            grabPoint_ = *hit;
        } else if (h.type != HandleType::Rotate) {
            const int axis = h.type == HandleType::MoveX ? 0 : h.type == HandleType::MoveY ? 1 : 2;
            Vec3 d;
            d[axis] = 1;
            if (h.type == HandleType::Height) {
                d = r.column(2);
                grabPoint_ = startNode_->position + d * (dimensions(*startNode_).z / 2);
            } else {
                grabPoint_ = doc_.find(*selection_.begin())->position;
            }
            const auto t = lineParameter(grabPoint_, d, ray.origin, ray.dir);
            if (!t)
                return;
            startParameter_ = *t;
        }
        drag_ = Drag::Handle;
        doc_.beginInteraction();
        return;
    }

    const bool additive = e->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier);
    Vec3 hit;
    if (const NodeId id = pick(pressPos_, &hit)) {
        Document::Ids next = selection_;
        if (additive) {
            if (!next.erase(id))
                next.insert(id);
        } else if (!next.count(id)) {
            next = {id};
        }
        setSelection(next);
        if (selection_.count(id)) {
            grabPoint_ = hit;
            remember();
            rememberBounds();
            drag_ = Drag::Pending; // becomes a move once the mouse travels
        }
        return;
    }
    if (!additive)
        setSelection({});
    drag_ = leftDragOrbits ? Drag::Orbit : Drag::Box;
}

void Viewport::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF pos = e->position(), step = pos - lastPos_;
    lastPos_ = pos;
    // Undo during a drag ends the interaction; stop dragging with it.
    if ((drag_ == Drag::Move || drag_ == Drag::Handle) && !doc_.inInteraction())
        finishDrag(false);
    switch (drag_) {
    case Drag::None: {
        if (sculpt_) {
            sculptMove(pos);
            return;
        }
        if (edgeNode_) {
            hoverEdge_ = edgeAt(pos);
            update();
            return;
        }
        if (measuring_) {
            hover_ = snapAt(pos);
            setCursor(Qt::CrossCursor);
            update();
            return;
        }
        bool overHandle = false;
        int hover = -1;
        for (const Handle& h : handles()) {
            const bool rotate = h.type == HandleType::Rotate;
            const bool over =
                QLineF(h.screen, pos).length() <= (rotate ? kRotateRadius : kHandleRadius);
            overHandle |= over;
            if (over && rotate)
                hover = h.axis;
        }
        if (hover != hoverAxis_) {
            hoverAxis_ = hover;
            update();
        }
        bool overLabel = false;
        for (const DimensionLabel& label : dimensionLabels())
            overLabel |= label.rect.contains(pos);
        if (hover >= 0)
            emit message(QString("%1: drag the arrow, or click it to type an angle.")
                             .arg(kTurnNames[hover]));
        setCursor(overLabel    ? Qt::IBeamCursor
                  : overHandle ? Qt::PointingHandCursor
                               : Qt::ArrowCursor);
        return;
    }
    case Drag::Pending:
        if ((pos - pressPos_).manhattanLength() < 4 || startPositions_.empty())
            return;
        drag_ = Drag::Move;
        doc_.beginInteraction();
        applyMove(pos, e->modifiers());
        break;
    case Drag::Move: applyMove(pos, e->modifiers()); break;
    case Drag::Handle: applyHandle(pos, e->modifiers()); break;
    case Drag::Orbit: {
        CameraState c = camera_;
        c.yaw = std::remainder(c.yaw - step.x() * 0.4, 360.0);
        c.pitch += step.y() * 0.4;
        setCamera(c);
        return;
    }
    case Drag::Pan: {
        const Vec3 up = upVector(), right = cross(eyeDirection() * -1.0, up);
        const double px = worldPerPixel(camera_.target);
        CameraState c = camera_;
        c.target = c.target - right * (step.x() * px) + up * (step.y() * px);
        setCamera(c);
        return;
    }
    case Drag::Box: break;
    }
    update();
}

void Viewport::mouseReleaseEvent(QMouseEvent* e)
{
    if (stroking_ && e->button() == Qt::LeftButton) {
        sculptRelease(true);
        update();
        return;
    }
    if (drag_ == Drag::Box) {
        const QRectF box = QRectF(pressPos_, e->position()).normalized();
        if (box.width() > 3 || box.height() > 3) {
            Document::Ids next = selection_;
            for (const auto& n : doc_.nodes())
                if (n->visible && box.contains(project(n->position)))
                    next.insert(n->id);
            setSelection(next);
        }
    }
    const bool clickedArrow = drag_ == Drag::Handle &&
                              activeHandle_.type == HandleType::Rotate && draggedDegrees_ == 0 &&
                              (e->position() - pressPos_).manhattanLength() < 4;
    const int axis = activeHandle_.axis;
    finishDrag(false);
    if (clickedArrow)
        editAngle(axis);
}

void Viewport::wheelEvent(QWheelEvent* e)
{
    CameraState c = camera_;
    const double factor = std::pow(0.999, e->angleDelta().y());
    // Zoom towards the point under the cursor.
    const Ray ray = rayAt(e->position());
    if (const auto hit = planeHit(ray.origin, ray.dir, c.target, eyeDirection()))
        c.target = *hit + (c.target - *hit) * factor;
    c.distance *= factor;
    setCamera(c);
}

void Viewport::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        if (drag_ != Drag::None)
            finishDrag(true);
        else if (sculpt_)
            stopSculpt();
        else if (edgeNode_)
            stopEdgePicking();
        else if (measuring_ && !measured_.empty()) {
            measured_.clear();
            update();
        } else if (measuring_)
            setMeasuring(false);
        else
            setSelection({});
        return;
    }
    Vec3 delta;
    const double yaw = std::round((camera_.yaw + 90) / 90) * 90 * kPi / 180;
    const Vec3 right{std::round(std::cos(yaw)), std::round(std::sin(yaw)), 0};
    const Vec3 forward{-right.y, right.x, 0};
    const bool vertical = e->modifiers() & Qt::ControlModifier;
    switch (e->key()) {
    case Qt::Key_Left: delta = right * -1.0; break;
    case Qt::Key_Right: delta = right; break;
    case Qt::Key_Up: delta = vertical ? Vec3{0, 0, 1} : forward; break;
    case Qt::Key_Down: delta = vertical ? Vec3{0, 0, -1} : forward * -1.0; break;
    default: QOpenGLWidget::keyPressEvent(e); return;
    }
    if (selection_.empty() || drag_ != Drag::None || sculpt_)
        return;
    const double step = (doc_.snapStep > 0 ? doc_.snapStep : 1) *
                        (e->modifiers() & Qt::ShiftModifier ? 10 : 1);
    applyEdit(selection_, [&](Node& n) { n.position = n.position + delta * step; });
}

// ---- drag and drop --------------------------------------------------------

Node Viewport::ghostAt(const QString& libraryId, const QPointF& screen) const
{
    Node n = libraryShape(libraryId);
    const Ray ray = rayAt(screen);
    Vec3 point;
    double surface = 0;
    if (pick(screen, &point))
        surface = point.z; // rest on top of whatever is under the cursor
    else if (const auto hit = planeHit(ray.origin, ray.dir, {}, {0, 0, 1}))
        point = *hit;
    else
        point = camera_.target;
    n.position = {snapped(point.x), snapped(point.y), surface + n.size.z / 2};
    return n;
}

void Viewport::addShape(const QString& libraryId)
{
    Node n = libraryShape(libraryId);
    Vec3 at{snapped(camera_.target.x), snapped(camera_.target.y), n.size.z / 2};
    // Step aside so repeated clicks do not stack objects on each other.
    auto occupied = [&] {
        return std::any_of(doc_.nodes().begin(), doc_.nodes().end(), [&](const NodePtr& o) {
            return std::abs(o->position.x - at.x) < 1 && std::abs(o->position.y - at.y) < 1;
        });
    };
    while (occupied())
        at.x += n.size.x + 5;
    n.position = at;
    setSelection({doc_.add(n)});
}

void Viewport::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kShapeMimeType))
        e->acceptProposedAction();
}

void Viewport::dragMoveEvent(QDragMoveEvent* e)
{
    if (!e->mimeData()->hasFormat(kShapeMimeType))
        return;
    ghost_ = ghostAt(QString::fromUtf8(e->mimeData()->data(kShapeMimeType)), e->position());
    e->acceptProposedAction();
    update();
}

void Viewport::dragLeaveEvent(QDragLeaveEvent*)
{
    ghost_.reset();
    update();
}

void Viewport::dropEvent(QDropEvent* e)
{
    if (!e->mimeData()->hasFormat(kShapeMimeType))
        return;
    const Node n = ghostAt(QString::fromUtf8(e->mimeData()->data(kShapeMimeType)), e->position());
    ghost_.reset();
    setSelection({doc_.add(n)});
    setFocus();
    e->acceptProposedAction();
}

// ---- rendering ------------------------------------------------------------

void Viewport::initializeGL()
{
    gpu_.reset();
    const auto version = context()->format().version();
    if (version < qMakePair(3, 3) || !initializeOpenGLFunctions()) {
        glError_ = "TinkerFab needs OpenGL 3.3 for the 3D view. Update your graphics driver, "
                   "or set LIBGL_ALWAYS_SOFTWARE=1 (Linux) or QT_OPENGL=software (Windows).";
        spdlog::error("OpenGL {}.{} is too old", version.first, version.second);
        return;
    }
    auto gpu = std::make_unique<Gpu>();
    if (!gpu->program.addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader) ||
        !gpu->program.addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader) ||
        !gpu->program.link()) {
        glError_ = "The graphics driver could not compile the 3D view's shaders.";
        spdlog::error("shader error: {}", gpu->program.log().toStdString());
        return;
    }

    // Ground grid: 200 mm square, 10 mm cells, heavier lines every 50 mm.
    std::vector<float> minor, major;
    for (int i = -100; i <= 100; i += 10) {
        auto& v = i % 50 == 0 ? major : minor;
        const float f = float(i);
        v.insert(v.end(), {f, -100, 0, f, 100, 0, -100, f, 0, 100, f, 0});
    }
    gpu->minorCount = int(minor.size() / 3);
    gpu->majorCount = int(major.size() / 3);
    std::vector<float> lines = minor;
    lines.insert(lines.end(), major.begin(), major.end());
    lines.insert(lines.end(), {-100, -100, 0.05f, -70, -100, 0.05f, -100, -100, 0.05f, -100, -70,
                               0.05f, -100, -100, 0.05f, -100, -100, 30});
    gpu->gridVao.create();
    gpu->gridVao.bind();
    gpu->gridBuffer.create();
    gpu->gridBuffer.bind();
    gpu->gridBuffer.allocate(lines.data(), int(lines.size() * sizeof(float)));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    gpu->gridVao.release();
    gpu_ = std::move(gpu);
    glError_.clear();
}

void Viewport::drawScene()
{
    Gpu& g = *gpu_;
    glViewport(0, 0, int(width() * devicePixelRatioF()), int(height() * devicePixelRatioF()));
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glStencilMask(0xff);
    glClearColor(float(background_.redF()), float(background_.greenF()),
                 float(background_.blueF()), 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const QMatrix4x4 vp = viewProjection();
    g.program.bind();
    g.program.setUniformValue("viewDir", qv(eyeDirection()));
    g.program.setUniformValue("offset", QVector2D(0, 0));

    auto uniforms = [&](const QMatrix4x4& model, const QColor& color, int mode) {
        g.program.setUniformValue("model", model);
        g.program.setUniformValue("mvp", vp * model);
        g.program.setUniformValue("normalMatrix", model.normalMatrix());
        g.program.setUniformValue("color", color);
        g.program.setUniformValue("mode", mode);
    };

    const bool dark = background_.lightnessF() < 0.5;
    auto gridColor = [&](double strength) {
        const QColor to = dark ? QColor(215, 228, 245) : QColor(40, 60, 90);
        auto mix = [&](int a, int b) { return int(a + (b - a) * strength); };
        return QColor(mix(background_.red(), to.red()), mix(background_.green(), to.green()),
                      mix(background_.blue(), to.blue()));
    };
    g.gridVao.bind();
    uniforms({}, gridColor(0.13), 0);
    glDrawArrays(GL_LINES, 0, g.minorCount);
    uniforms({}, gridColor(0.30), 0);
    glDrawArrays(GL_LINES, g.minorCount, g.majorCount);
    const QColor axisColors[3] = {{235, 85, 85}, {80, 195, 100}, {80, 145, 250}};
    for (int axis = 0; axis < 3; ++axis) {
        uniforms({}, axisColors[axis], 0);
        glDrawArrays(GL_LINES, g.minorCount + g.majorCount + 2 * axis, 2);
    }
    g.gridVao.release();

    std::set<std::uint64_t> used;
    auto buffers = [&](const Node& n) -> Gpu::Buffers& {
        const Mesh& mesh = localMesh(n);
        used.insert(mesh.serial);
        auto& slot = g.meshes[mesh.serial];
        if (slot)
            return *slot;
        slot = std::make_unique<Gpu::Buffers>();
        std::vector<float> interleaved;
        interleaved.reserve(mesh.positions.size() * 2);
        for (size_t i = 0; i < mesh.positions.size(); i += 3) {
            interleaved.insert(interleaved.end(), &mesh.positions[i], &mesh.positions[i] + 3);
            interleaved.insert(interleaved.end(), &mesh.normals[i], &mesh.normals[i] + 3);
        }
        auto upload = [&](QOpenGLVertexArrayObject& vao, QOpenGLBuffer& vbo,
                          const std::vector<float>& data, int stride) {
            vao.create();
            vao.bind();
            vbo.create();
            vbo.bind();
            vbo.allocate(data.data(), int(data.size() * sizeof(float)));
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride * int(sizeof(float)), nullptr);
            if (stride == 6) {
                glEnableVertexAttribArray(1);
                glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride * int(sizeof(float)),
                                      reinterpret_cast<void*>(3 * sizeof(float)));
            }
            vao.release();
        };
        upload(slot->faces, slot->faceBuffer, interleaved, 6);
        upload(slot->edges, slot->edgeBuffer, mesh.edges, 3);
        slot->faceCount = int(mesh.positions.size() / 3);
        slot->edgeCount = int(mesh.edges.size() / 3);
        return *slot;
    };

    auto matrix = [](const Affine& a) {
        const auto& m = a.linear.m;
        return QMatrix4x4(float(m[0][0]), float(m[0][1]), float(m[0][2]), float(a.translation.x),
                          float(m[1][0]), float(m[1][1]), float(m[1][2]), float(a.translation.y),
                          float(m[2][0]), float(m[2][1]), float(m[2][2]), float(a.translation.z),
                          0, 0, 0, 1);
    };

    if (sculpt_ && sculptDirty_) {
        const ClayMesh& skin = sculpt_->mesh();
        std::vector<float> data;
        data.reserve(skin.triangles.size() * 6);
        for (std::uint32_t i : skin.triangles) {
            data.insert(data.end(), &skin.vertices[3 * i], &skin.vertices[3 * i] + 3);
            data.insert(data.end(), &sculpt_->normals()[3 * i], &sculpt_->normals()[3 * i] + 3);
        }
        Gpu::Buffers& b = g.sculpt;
        const bool fresh = !b.faces.isCreated();
        if (fresh) {
            b.faces.create();
            b.faceBuffer.create();
        }
        b.faces.bind();
        b.faceBuffer.bind();
        b.faceBuffer.allocate(data.data(), int(data.size() * sizeof(float)));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * int(sizeof(float)), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * int(sizeof(float)),
                              reinterpret_cast<void*>(3 * sizeof(float)));
        b.faces.release();
        b.faceCount = int(skin.triangles.size());
        sculptDirty_ = false;
    }
    auto isSculpted = [&](const Node& n) { return sculpt_ && sculptNode_ && n.id == sculptNode_->id; };

    auto draw = [&](const Node& n, float alpha) {
        if (isSculpted(n)) { // already in scene coordinates
            uniforms({}, QColor::fromRgbF(n.color.r, n.color.g, n.color.b), 1);
            g.sculpt.faces.bind();
            glDrawArrays(GL_TRIANGLES, 0, g.sculpt.faceCount);
            g.sculpt.faces.release();
            return;
        }
        forEachPart(n, [&](const Node& part, const Affine& outer, bool hole) {
            Gpu::Buffers& b = buffers(part);
            const QMatrix4x4 model = matrix(outer * part.transform());
            const QColor color = hole ? QColor(150, 160, 175, int(120 * alpha))
                                      : QColor::fromRgbF(part.color.r, part.color.g, part.color.b,
                                                         float(1 - part.transparency) * alpha);
            uniforms(model, color, hole ? 2 : 1);
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1, 1);
            b.faces.bind();
            glDrawArrays(GL_TRIANGLES, 0, b.faceCount);
            b.faces.release();
            glDisable(GL_POLYGON_OFFSET_FILL);
            uniforms(model, QColor(30, 36, 48, hole ? 130 : 70), 0);
            b.edges.bind();
            glDrawArrays(GL_LINES, 0, b.edgeCount);
            b.edges.release();
        });
    };

    auto isOpaque = [](const Node& n) { return !n.hole && n.transparency <= 0; };
    for (const auto& n : doc_.nodes())
        if (n->visible && (isOpaque(*n) || isSculpted(*n)))
            draw(*n, 1);
    glDepthMask(GL_FALSE);
    for (const auto& n : doc_.nodes())
        if (n->visible && !isOpaque(*n) && !isSculpted(*n))
            draw(*n, 1);
    if (ghost_)
        draw(*ghost_, 0.55f);

    // Selection outline: stamp the silhouette into the stencil buffer, then
    // draw nudged copies only outside it.
    glDisable(GL_DEPTH_TEST);
    for (NodeId id : selection_) {
        const auto n = doc_.find(id);
        if (!n || !n->visible || isSculpted(*n))
            continue;
        auto silhouette = [&] {
            forEachPart(*n, [&](const Node& part, const Affine& outer, bool) {
                Gpu::Buffers& b = buffers(part);
                uniforms(matrix(outer * part.transform()), kAccent, 0);
                b.faces.bind();
                glDrawArrays(GL_TRIANGLES, 0, b.faceCount);
                b.faces.release();
            });
        };
        glClear(GL_STENCIL_BUFFER_BIT);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, 1, 0xff);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        silhouette();
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glStencilFunc(GL_NOTEQUAL, 1, 0xff);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        for (int i = 0; i < 8; ++i) {
            const double a = i * kPi / 4;
            g.program.setUniformValue("offset", QVector2D(float(std::cos(a) * 4.4 / width()),
                                                          float(std::sin(a) * 4.4 / height())));
            silhouette();
        }
        g.program.setUniformValue("offset", QVector2D(0, 0));
        glDisable(GL_STENCIL_TEST);
    }

    glDepthMask(GL_TRUE);
    g.program.release();
    for (auto it = g.meshes.begin(); it != g.meshes.end();)
        it = used.count(it->first) ? std::next(it) : g.meshes.erase(it);
}

void Viewport::paintGL()
{
    QPainter p(this);
    if (gpu_) {
        p.beginNativePainting();
        drawScene();
        p.endNativePainting();
    } else {
        p.fillRect(rect(), background_);
        p.setPen(background_.lightnessF() < 0.5 ? Qt::white : Qt::black);
        p.drawText(rect().adjusted(40, 40, -40, -40), Qt::AlignCenter | Qt::TextWordWrap, glError_);
    }
    p.setRenderHint(QPainter::Antialiasing);
    drawOverlay(p);
}

namespace {
void drawLabel(QPainter& p, const QPointF& at, const QString& text)
{
    QRectF r = p.fontMetrics().boundingRect(text);
    r.adjust(-7, -4, 7, 4);
    r.moveCenter(at);
    p.setPen(QPen(QColor(112, 124, 140), 1));
    p.setBrush(QColor(33, 37, 42, 238));
    p.drawRoundedRect(r, 5, 5);
    p.setPen(QColor(232, 236, 242));
    p.drawText(r, Qt::AlignCenter, text);
}
} // namespace

void Viewport::drawMeasurement(QPainter& p)
{
    auto marker = [&](const MeasurePoint& m) {
        const QPointF at = project(m.position);
        p.setPen(QPen(QColor(20, 22, 26), 3.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(at, 5, 5);
        p.setPen(QPen(QColor(255, 196, 60), 2));
        p.drawEllipse(at, 5, 5);
    };
    for (const MeasurePoint& m : measured_)
        marker(m);
    std::optional<Vec3> end;
    if (measured_.size() == 2)
        end = measured_[1].position;
    else if (hover_)
        end = hover_->position;
    if (!measured_.empty() && end) {
        const Vec3 start = measured_[0].position, d = *end - start;
        const QPointF a = project(start), b = project(*end);
        p.setPen(QPen(QColor(20, 22, 26), 4));
        p.drawLine(a, b);
        p.setPen(QPen(QColor(255, 196, 60), 2));
        p.drawLine(a, b);
        const QString unit = unitSuffix(doc_.units);
        const QPointF middle = (a + b) / 2;
        drawLabel(p, middle + QPointF(0, -16),
                  QString("%1 %2").arg(lengthText(length(d)), unit));
        drawLabel(p, middle + QPointF(0, 10),
                  QString("X %1   Y %2   Z %3")
                      .arg(lengthText(std::abs(d.x)), lengthText(std::abs(d.y)),
                           lengthText(std::abs(d.z))));
    }
    if (hover_) {
        marker(*hover_);
        drawLabel(p, project(hover_->position) + QPointF(0, 24), hover_->kind);
    }
}

void Viewport::drawOverlay(QPainter& p)
{
    // The measuring tool takes over from the editing handles.
    const bool editing = !measuring_ && !edgeNode_ && !sculpt_;
    const auto list = editing ? handles() : std::vector<Handle>{};
    const auto single = singleEditable();
    const bool turning = drag_ == Drag::Handle && activeHandle_.type == HandleType::Rotate;

    if (editing && drag_ != Drag::Orbit && drag_ != Drag::Pan)
        drawRotation(p, list);

    for (const Handle& h : list) {
        if (turning)
            break; // only the dial while rotating
        p.setOpacity(1.0);
        p.setPen(QPen(QColor(30, 36, 48), 1.4));
        p.setBrush(Qt::white);
        switch (h.type) {
        case HandleType::Resize:
            p.setOpacity(h.behind ? 0.35 : 1.0);
            p.drawRect(QRectF(h.screen - QPointF(4.5, 4.5), QSizeF(9, 9)));
            break;
        case HandleType::Height:
            p.setBrush(kAccent);
            p.setPen(QPen(Qt::white, 1.4));
            p.drawRect(QRectF(h.screen - QPointF(4.5, 4.5), QSizeF(9, 9)));
            break;
        case HandleType::Lift:
        case HandleType::MoveX:
        case HandleType::MoveY: {
            const int axis = h.type == HandleType::MoveX ? 0 : h.type == HandleType::MoveY ? 1 : 2;
            const QColor colors[3] = {{220, 60, 60}, {50, 160, 70}, {40, 100, 220}};
            Vec3 d;
            d[axis] = 1;
            QPointF dir = project(camera_.target + d * 10) - project(camera_.target);
            const double len = std::hypot(dir.x(), dir.y());
            dir = len > 0.5 ? dir / len : QPointF(0, -1);
            if (h.type != HandleType::Lift && eyeDirection()[axis] < 0)
                dir = -dir; // point away from the object
            const QPointF side(-dir.y(), dir.x());
            p.setBrush(colors[axis]);
            p.setPen(QPen(Qt::white, 1));
            p.drawPolygon(QPolygonF{h.screen + dir * 10, h.screen - dir * 5 + side * 7,
                                    h.screen - dir * 5 - side * 7});
            break;
        }
        case HandleType::Rotate:
            break; // drawn by drawRotation
        }
    }

    p.setOpacity(1.0);
    if (editing && drag_ != Drag::Orbit && drag_ != Drag::Pan && drag_ != Drag::Move &&
        !turning &&
        hoverAxis_ < 0) {
        if (const auto gap = gapBelow()) {
            const QPointF a = project(gap->from), b = project(gap->to), tick(6, 0);
            p.setPen(QPen(QColor(255, 190, 60), 1.6, Qt::DashLine));
            p.drawLine(a, b);
            p.setPen(QPen(QColor(255, 190, 60), 1.6));
            p.drawLine(a - tick, a + tick);
            p.drawLine(b - tick, b + tick);
        }
        for (const DimensionLabel& label : dimensionLabels())
            drawLabel(p, label.rect.center(), label.text);
    }
    if (cutPlane_) {
        Bounds all;
        for (NodeId id : selection_)
            if (const auto n = doc_.find(id)) {
                const Bounds b = worldBounds(*n);
                all.add(b.min);
                all.add(b.max);
            }
        if (all.valid()) {
            const auto [axis, at] = *cutPlane_;
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            const double mu = 0.15 * all.size()[u] + 2, mv = 0.15 * all.size()[v] + 2;
            auto corner = [&](double a, double b) {
                Vec3 c;
                c[axis] = at;
                c[u] = a;
                c[v] = b;
                return project(c);
            };
            p.setPen(QPen(QColor(255, 170, 40), 2));
            p.setBrush(QColor(255, 170, 40, 70));
            p.drawPolygon(QPolygonF{corner(all.min[u] - mu, all.min[v] - mv),
                                    corner(all.max[u] + mu, all.min[v] - mv),
                                    corner(all.max[u] + mu, all.max[v] + mv),
                                    corner(all.min[u] - mu, all.max[v] + mv)});
        }
    }
    p.setPen(QPen(QColor(255, 90, 200), 1.5, Qt::DashLine));
    for (const SnapGuide& g : guides_)
        p.drawLine(project(g.from), project(g.to));
    if (measuring_)
        drawMeasurement(p);
    if (edgeNode_)
        drawEdgePicking(p);
    if (sculpt_)
        drawBrush(p);
    if (drag_ == Drag::Box) {
        p.setPen(QPen(kAccent, 1, Qt::DashLine));
        p.setBrush(QColor(32, 132, 255, 30));
        p.drawRect(QRectF(pressPos_, lastPos_).normalized());
    }
    if (!dragLabel_.isEmpty())
        drawLabel(p, lastPos_ + QPointF(0, -28), dragLabel_);
    if (doc_.nodes().empty() && !ghost_) {
        p.setPen(background_.lightnessF() < 0.5 ? QColor(178, 188, 202) : QColor(80, 92, 110));
        p.drawText(rect().adjusted(0, 0, 0, -30), Qt::AlignBottom | Qt::AlignHCenter,
                   "Drag a shape from the left, or double-click it, to start building.");
    }
    if (!toast_.isEmpty())
        drawLabel(p, QPointF(width() / 2.0, 26), toast_);
    drawNavCube(p);
    drawAxes(p);
}

void Viewport::drawAxes(QPainter& p)
{
    const Vec3 toEye = eyeDirection(), up = upVector(), right = cross(toEye * -1.0, up);
    const QPointF origin(36, height() - 36);
    const QColor colors[3] = {{235, 85, 85}, {80, 195, 100}, {80, 145, 250}};
    for (int axis = 0; axis < 3; ++axis) {
        Vec3 d;
        d[axis] = 1;
        const QPointF tip = origin + QPointF(dot(d, right), -dot(d, up)) * 22;
        p.setPen(QPen(colors[axis], 2));
        p.drawLine(origin, tip);
        p.drawText(tip + (tip - origin) * 0.3 + QPointF(-3, 4), QString(QChar("XYZ"[axis])));
    }
}

// ---- navigation cube ------------------------------------------------------

namespace {
struct CubeFace {
    const char* name;
    Vec3 normal, u, v;
    StandardView view;
};
const CubeFace kFaces[] = {
    {"TOP", {0, 0, 1}, {1, 0, 0}, {0, 1, 0}, StandardView::Top},
    {"BOTTOM", {0, 0, -1}, {1, 0, 0}, {0, -1, 0}, StandardView::Bottom},
    {"FRONT", {0, -1, 0}, {1, 0, 0}, {0, 0, 1}, StandardView::Front},
    {"BACK", {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}, StandardView::Back},
    {"RIGHT", {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, StandardView::Right},
    {"LEFT", {-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, StandardView::Left},
};
} // namespace

void Viewport::drawNavCube(QPainter& p)
{
    const Vec3 toEye = eyeDirection(), up = upVector(), right = cross(toEye * -1.0, up);
    const QPointF center(width() - 52, 52);
    auto screen = [&](const Vec3& v) {
        return center + QPointF(dot(v, right), -dot(v, up)) * 24;
    };
    QFont font = p.font();
    font.setPointSizeF(7);
    font.setBold(true);
    p.save();
    p.setFont(font);
    for (const CubeFace& f : kFaces) {
        const double facing = dot(f.normal, toEye);
        if (facing <= 0.02)
            continue;
        const QPolygonF quad{screen(f.normal - f.u - f.v), screen(f.normal + f.u - f.v),
                             screen(f.normal + f.u + f.v), screen(f.normal - f.u + f.v)};
        p.setPen(QPen(QColor(150, 162, 180), 1));
        p.setBrush(QColor::fromHsv(213, 40, int(70 + 45 * facing)));
        p.drawPolygon(quad);
        if (facing > 0.45) {
            p.setPen(QColor(232, 236, 242));
            p.drawText(QRectF(screen(f.normal) - QPointF(30, 8), QSizeF(60, 16)), Qt::AlignCenter,
                       f.name);
        }
    }
    p.restore();
}

bool Viewport::clickNavCube(const QPointF& pos)
{
    const Vec3 toEye = eyeDirection(), up = upVector(), right = cross(toEye * -1.0, up);
    const QPointF center(width() - 52, 52);
    auto screen = [&](const Vec3& v) {
        return center + QPointF(dot(v, right), -dot(v, up)) * 24;
    };
    for (const CubeFace& f : kFaces) {
        if (dot(f.normal, toEye) <= 0.02)
            continue;
        const QPolygonF quad{screen(f.normal - f.u - f.v), screen(f.normal + f.u - f.v),
                             screen(f.normal + f.u + f.v), screen(f.normal - f.u + f.v)};
        if (quad.containsPoint(pos, Qt::OddEvenFill)) {
            setView(f.view);
            return true;
        }
    }
    return false;
}

} // namespace tf
