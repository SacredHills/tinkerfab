#pragma once
#include "core/Clay.h"
#include "core/ProjectIO.h"
#include "core/Shaping.h"
#include "core/Snapping.h"

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QTimer>

#include <map>
#include <memory>
#include <set>

class QLineEdit;
class QPainter;

namespace tf {

constexpr const char* kShapeMimeType = "application/x-tinkerfab-shape";

enum class HandleType { Resize, Height, Lift, MoveX, MoveY, Rotate };

struct Handle {
    HandleType type;
    int sx = 0, sy = 0; // Resize: which side along local X / Y
    int axis = 2;       // Rotate: world axis
    QPointF screen;
    bool behind = false;
    double ringAngle = 0; // Rotate: where on its ring the arrow sits, radians
};

// A clickable size next to the selected object (axis 0 width, 1 depth, 2 height,
// kGapLabel the space underneath).
struct DimensionLabel {
    int axis;
    QRectF rect;
    QString text;
};

constexpr int kGapLabel = 3;

// The space under the selected object: what is left below a hole, down to the
// underside of the solid it cuts, or else the height above the floor.
struct GapMeasure {
    Vec3 from, to; // straight up, from the reference level to the object's underside
    double mm;     // to.z - from.z
    bool underHole;
};

// A point the measuring tool caught, and what kind of point it is.
struct MeasurePoint {
    Vec3 position;
    QString kind;
};

// While moving: a line showing what the object has lined up with.
struct SnapGuide {
    Vec3 from, to;
};

enum class StandardView { Home, Top, Bottom, Front, Back, Left, Right };

class Viewport : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT
public:
    explicit Viewport(Document& doc, QWidget* parent = nullptr);
    ~Viewport() override;

    const Document::Ids& selection() const { return selection_; }
    void setSelection(const Document::Ids& ids);
    // Drop ids that no longer exist (after undo, load, delete).
    void pruneSelection();

    CameraState camera() const { return camera_; }
    void setCamera(const CameraState& c);
    void setView(StandardView view);
    void setOrthographic(bool on);
    void frame(bool selectionOnly);

    bool lockProportions = false;
    bool snapObjects = true; // moved objects line up with others (Alt: off)
    bool leftDragOrbits = false;

    static QColor defaultBackground() { return {58, 64, 72}; } // gunmetal
    QColor background() const { return background_; }
    void setBackground(const QColor& color);

    // Measuring: click two points to read the distance between them.
    void setMeasuring(bool on);
    bool measuring() const { return measuring_; }
    MeasurePoint snapAt(const QPointF& screen) const;
    const std::vector<MeasurePoint>& measurePoints() const { return measured_; }
    std::optional<double> measuredDistance() const;
    const std::vector<SnapGuide>& guides() const { return guides_; }
    // Choosing edges of one object to round. Throws GeometryError if it has none.
    void startEdgePicking(NodeId id);
    void stopEdgePicking();
    bool pickingEdges() const { return edgeNode_ != nullptr; }
    NodeId edgeNode() const { return edgeNode_ ? edgeNode_->id : 0; }
    const std::vector<EdgeLine>& edgeLines() const { return edgeLines_; }
    std::vector<int> pickedEdges() const { return {picked_.begin(), picked_.end()}; }
    void pickAllEdges();
    // Brushing a clay object. Throws GeometryError if it is not one.
    struct SculptSettings {
        Brush brush = Brush::Pull;
        double radius = 5, strength = 0.5;
        bool mirror = true;    // both sides, across the object's middle (X)
        bool addDetail = true; // split the skin finer under a small brush
    };
    void startSculpt(NodeId id);
    void stopSculpt();
    bool sculpting() const { return sculpt_ != nullptr; }
    void setSculptSettings(const SculptSettings& s);
    const SculptSettings& sculptSettings() const { return sculptSettings_; }
    // Preview of a cut across the selection: the plane `axis` = `at`.
    void setCutPlane(std::optional<std::pair<int, double>> plane);
    // Add a library shape at the centre of the view.
    void addShape(const QString& libraryId);
    void showMessage(const QString& text);
    // False if OpenGL 3.3 is unavailable and the fallback message is shown.
    bool renderingAvailable() const { return gpu_ != nullptr; }

    QPointF project(const Vec3& world) const;
    std::vector<Handle> handles() const;
    std::vector<DimensionLabel> dimensionLabels() const;
    std::optional<GapMeasure> gapBelow() const;
    // Open a text box over a size label. Enter applies, Escape cancels.
    void editDimension(int axis);
    // Open a text box asking how far to turn about a world axis.
    void editAngle(int axis);
    QLineEdit* dimensionEditor() const { return editor_; }
    // Angle of the rotation being dragged, in degrees.
    double draggedAngle() const { return draggedDegrees_; }
    NodeId pick(const QPointF& screen, Vec3* hit = nullptr) const;

signals:
    void selectionChanged();
    void cameraChanged();
    void message(const QString& text);
    void measuringChanged(bool on);
    void edgesChanged();
    void sculptChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void initializeGL() override;
    void paintGL() override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    struct Gpu;
    struct Ray {
        Vec3 origin, dir;
    };
    enum class Drag { None, Pending, Move, Handle, Orbit, Pan, Box };

    Vec3 eyeDirection() const; // from target towards the camera
    Vec3 eye() const;
    Vec3 upVector() const;
    QMatrix4x4 viewProjection() const;
    Ray rayAt(const QPointF& screen) const;
    double worldPerPixel(const Vec3& at) const;
    NodePtr singleEditable() const;
    Node ghostAt(const QString& libraryId, const QPointF& screen) const;

    void applyMove(const QPointF& pos, Qt::KeyboardModifiers modifiers);
    // Bounds of the dragged objects where they started, and of everything else.
    void rememberBounds();
    // Movement along an axis after lining up with objects, else the grid.
    double snappedDelta(double delta, int axis, bool objects, double tolerance);
    void drawMeasurement(QPainter& p);
    QString lengthText(double mm) const;
    void applyHandle(const QPointF& pos, Qt::KeyboardModifiers modifiers);
    void applyEdit(const Document::Ids& ids, const std::function<void(Node&)>& change);
    double snapped(double v) const;
    void finishDrag(bool cancel);

    void openEditor(const QPointF& at, const QString& text, int selectLength);
    double ringRadius(const Node& node) const;
    Vec3 ringPoint(const Node& node, int axis, double angle, double radius) const;
    // Angle of the cursor on a rotation ring, and how far out it is (radii).
    std::optional<std::pair<double, double>> ringHit(const Node& node, int axis,
                                                     const QPointF& screen) const;
    void drawRotation(QPainter& p, const std::vector<Handle>& handles);
    void closeEditor();
    void applyTypedDimension();
    void drawScene();
    void drawOverlay(QPainter& p);
    void drawNavCube(QPainter& p);
    void drawAxes(QPainter& p);
    bool clickNavCube(const QPointF& pos);

    Document& doc_;
    QColor background_ = defaultBackground();
    Document::Ids selection_;
    CameraState camera_;

    Drag drag_ = Drag::None;
    QPointF pressPos_, lastPos_;
    Handle activeHandle_{HandleType::Lift, 0, 0, 2, {}, false, 0};
    NodePtr startNode_;                       // single selection at drag start
    std::map<NodeId, Vec3> startPositions_;
    Vec3 grabPoint_;
    double startParameter_ = 0;
    QString dragLabel_;
    std::optional<Node> ghost_;

    QLineEdit* editor_ = nullptr;
    int editorAxis_ = 0;
    bool editorRotates_ = false;
    int hoverAxis_ = -1;         // rotation arrow under the cursor
    double dragStartAngle_ = 0;  // radians
    double draggedDegrees_ = 0;
    NodeId editorNode_ = 0;

    Bounds startBounds_;
    std::vector<Bounds> otherBounds_;
    std::vector<SnapGuide> guides_;

    std::optional<ClaySculpt::Hit> sculptHit(const QPointF& screen) const;
    void sculptPress(const QPointF& screen, Qt::KeyboardModifiers keys);
    void sculptMove(const QPointF& screen);
    void sculptRelease(bool keep);
    void syncSculpt(); // follow undo and other outside changes
    void drawBrush(QPainter& p);

    std::unique_ptr<ClaySculpt> sculpt_;
    NodePtr sculptNode_;
    SculptSettings sculptSettings_;
    double mirrorX_ = 0;
    bool stroking_ = false, strokeChanged_ = false, committingStroke_ = false;
    bool sculptDirty_ = false; // the drawn copy needs uploading
    Brush strokeBrush_ = Brush::Pull;
    QPointF lastDab_;
    Vec3 grabFrom_;
    std::optional<ClaySculpt::Hit> brushAt_;

    // The edge under the cursor, or 0.
    int edgeAt(const QPointF& screen) const;
    void drawEdgePicking(QPainter& p);

    NodePtr edgeNode_; // as it was when picking started
    std::vector<EdgeLine> edgeLines_;
    std::set<int> picked_;
    int hoverEdge_ = 0;
    std::optional<std::pair<int, double>> cutPlane_;
    bool measuring_ = false;
    std::vector<MeasurePoint> measured_; // none, one or two
    std::optional<MeasurePoint> hover_;
    Document::Nodes measuredScene_;      // a changed scene voids the measurement
    mutable std::map<std::uint64_t, std::vector<SnapPoint>> outlineCache_; // by mesh

    QString toast_;
    QTimer toastTimer_;

    std::unique_ptr<Gpu> gpu_;
    QString glError_;
};

} // namespace tf
