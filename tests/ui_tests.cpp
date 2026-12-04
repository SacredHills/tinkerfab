#include "app/MainWindow.h"
#include "app/TextShape.h"
#include "core/Clay.h"
#include "core/Import.h"
#include "core/ProjectIO.h"
#include "core/ThreeMf.h"
#include "app/ObjectTree.h"
#include "app/AdvancedPanel.h"
#include "app/AiLink.h"
#include "app/AiSetup.h"
#include "app/SculptPanel.h"
#include "app/TexturePanel.h"
#include "app/PropertiesPanel.h"
#include "app/SketchDialog.h"
#include "app/ShapeLibrary.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QTabWidget>
#include <QDockWidget>
#include <QDir>
#include <QFileInfo>
#include <QSpinBox>
#include <QPushButton>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QProgressDialog>
#include <QTimer>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

using namespace tf;

namespace {

class Ui : public ::testing::Test {
protected:
    void SetUp() override
    {
        window.resize(1200, 800);
        window.show();
        QApplication::processEvents();
    }
    void TearDown() override { window.document().markSaved(); }

    Viewport& view() { return window.viewport(); }
    Document& doc() { return window.document(); }

    void mouse(QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held,
               Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QMouseEvent e(type, at, view().mapToGlobal(at), button, held, mods);
        QApplication::sendEvent(&view(), &e);
    }
    void drag(QPointF from, QPointF to, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, mods);
        mouse(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton, mods);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, mods);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, mods);
    }
    void click(QPointF at, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, mods);
        mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, mods);
    }
    NodePtr addCube(double x = 0, double y = 0)
    {
        Node n = makeShape("cube");
        n.position = {x, y, 10};
        const NodeId id = doc().add(n);
        view().setSelection({id});
        return doc().find(id);
    }
    NodePtr only() { return doc().nodes().front(); }
    Handle handle(HandleType type, int sx = 0, int sy = 0, int axis = 2)
    {
        for (const Handle& h : view().handles())
            if (h.type == type && (type != HandleType::Resize || (h.sx == sx && h.sy == sy)) &&
                (type != HandleType::Rotate || h.axis == axis))
                return h;
        ADD_FAILURE() << "handle not found";
        return {type, 0, 0, 2, {}, false, 0};
    }
    QDoubleSpinBox* field(const char* name)
    {
        return window.properties().findChild<QDoubleSpinBox*>(name);
    }

    MainWindow window;
};

} // namespace

TEST_F(Ui, DroppingALibraryShapeCreatesItOnTheFloor)
{
    QMimeData mime;
    mime.setData(kShapeMimeType, "cylinder");
    const QPointF at = view().project({30, 20, 0});
    QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view(), &enter);
    QDropEvent drop(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view(), &drop);

    ASSERT_EQ(doc().nodes().size(), 1u);
    EXPECT_EQ(only()->kind, ShapeKind::Cylinder);
    EXPECT_NEAR(only()->position.x, 30, 1.01);
    EXPECT_NEAR(only()->position.y, 20, 1.01);
    EXPECT_NEAR(only()->position.z, 10, 1e-9);
    EXPECT_EQ(view().selection().count(only()->id), 1u);
}

TEST_F(Ui, LibraryHasEveryShapeAndSearches)
{
    QListWidget* list = window.library().list();
    ASSERT_EQ(list->count(), 13);
    window.library().setFilter("box");
    int shown = 0;
    for (int i = 0; i < list->count(); ++i)
        shown += !list->item(i)->isHidden();
    EXPECT_EQ(shown, 2); // Box, Rounded box
}

TEST_F(Ui, ClickSelectsAndEmptySpaceDeselects)
{
    const auto a = addCube(-30, 0);
    const auto b = addCube(30, 0);
    click(view().project({-30, 0, 20}));
    EXPECT_EQ(view().selection(), (Document::Ids{a->id}));
    click(view().project({30, 0, 20}), Qt::ShiftModifier);
    EXPECT_EQ(view().selection(), (Document::Ids{a->id, b->id}));
    click({20, 20});
    EXPECT_TRUE(view().selection().empty());
}

TEST_F(Ui, DraggingAnObjectMovesItAsOneUndoStep)
{
    addCube();
    view().setView(StandardView::Top);
    const QPointF from = view().project({0, 0, 20});
    drag(from, view().project({25, 10, 20}));
    EXPECT_NEAR(only()->position.x, 25, 1.01);
    EXPECT_NEAR(only()->position.y, 10, 1.01);
    window.action("undo")->trigger();
    ASSERT_EQ(doc().nodes().size(), 1u);
    EXPECT_EQ(only()->position.x, 0);
    window.action("redo")->trigger();
    EXPECT_NEAR(only()->position.x, 25, 1.01);
}

TEST_F(Ui, CornerHandleResizesAndKeepsTheOppositeCorner)
{
    addCube();
    const QPointF from = handle(HandleType::Resize, 1, -1).screen;
    drag(from, view().project({20, -15, 0}));
    EXPECT_NEAR(only()->size.x, 30, 1.01);
    EXPECT_NEAR(only()->size.y, 25, 1.01);
    EXPECT_EQ(only()->size.z, 20);
    const Bounds b = worldBounds(*only());
    EXPECT_NEAR(b.min.x, -10, 1e-6);
    EXPECT_NEAR(b.max.y, 10, 1e-6);
}

TEST_F(Ui, HeightHandleAndUniformResize)
{
    addCube();
    drag(handle(HandleType::Height).screen, view().project({0, 0, 35}));
    EXPECT_NEAR(only()->size.z, 35, 1.01);
    EXPECT_NEAR(worldBounds(*only()).min.z, 0, 1e-6);
    doc().undo();
    drag(handle(HandleType::Height).screen, view().project({0, 0, 40}), Qt::ShiftModifier);
    EXPECT_NEAR(only()->size.x, only()->size.z, 1e-6);
    EXPECT_NEAR(only()->size.x, 40, 1.01);
}

TEST_F(Ui, LiftAndRotateHandles)
{
    addCube();
    const Handle lift = handle(HandleType::Lift);
    const double dy = view().project({0, 0, 15}).y() - view().project({0, 0, 0}).y();
    drag(lift.screen, lift.screen + QPointF(0, dy));
    EXPECT_NEAR(only()->position.z, 25, 2.01);

    view().setView(StandardView::Top);
    const QPointF center = view().project(only()->position);
    const QPointF knob = handle(HandleType::Rotate).screen;
    const QPointF r = knob - center;
    drag(knob, center + QPointF(r.y(), -r.x())); // 90° counter-clockwise
    EXPECT_NEAR(only()->rotation.z, 90, 1e-6);
}

TEST_F(Ui, EveryRotateArrowTurnsAboutItsOwnAxis)
{
    for (int axis = 0; axis < 3; ++axis) {
        SCOPED_TRACE(axis);
        doc().reset({});
        const auto cube = addCube();
        const Handle arrow = handle(HandleType::Rotate, 0, 0, axis);
        // Drag about a quarter turn around the centre.
        const QPointF centre = view().project(cube->position);
        const QPointF out = arrow.screen - centre;
        mouse(QEvent::MouseButtonPress, arrow.screen, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, centre + QPointF(out.y(), -out.x()), Qt::NoButton,
              Qt::LeftButton);
        const double turned = view().draggedAngle();
        mouse(QEvent::MouseButtonRelease, arrow.screen, Qt::LeftButton, Qt::NoButton);
        EXPECT_GE(std::abs(turned), 30);
        const Mat3 expected = axisRotation(axis, turned);
        const Mat3 actual = rotationMatrix(only()->rotation);
        for (int i = 0; i < 3; ++i)
            EXPECT_LT(length(actual.column(i) - expected.column(i)), 1e-6);
    }
}

TEST_F(Ui, ClickingARotateArrowLetsYouTypeTheAngle)
{
    addCube();
    click(handle(HandleType::Rotate, 0, 0, 2).screen);
    QLineEdit* editor = view().dimensionEditor();
    ASSERT_TRUE(editor && editor->isVisible());
    EXPECT_EQ(only()->rotation.z, 0) << "a click alone must not turn anything";
    editor->setText("30");
    QTest::keyClick(editor, Qt::Key_Return);
    EXPECT_NEAR(only()->rotation.z, 30, 1e-6);
}

TEST_F(Ui, ImportedFilesArriveSelectedAndBehaveLikeShapes)
{
    QTemporaryDir dir;
    const QString path = dir.filePath("logo.svg");
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("<svg xmlns='http://www.w3.org/2000/svg' width='30mm' height='20mm' "
               "viewBox='0 0 30 20'><rect width='30' height='20'/></svg>");
    file.close();
    ASSERT_TRUE(window.importModel(path));
    EXPECT_EQ(view().selection().size(), 1u);
    EXPECT_EQ(only()->kind, ShapeKind::Imported);
    view().editDimension(2);
    ASSERT_TRUE(view().dimensionEditor());
    view().dimensionEditor()->setText("12");
    QTest::keyClick(view().dimensionEditor(), Qt::Key_Return);
    EXPECT_NEAR(only()->size.z, 12, 1e-6);
    EXPECT_NEAR(worldBounds(*only()).min.z, 0, 1e-6);
}

TEST_F(Ui, TextIsSolidLetteringThatCanBeReworded)
{
    view().addShape("text");
    ASSERT_EQ(doc().nodes().size(), 1u);
    const auto first = only();
    EXPECT_EQ(first->text, "TEXT");
    EXPECT_NEAR(first->size.y, 20, 1) << "capitals are 20 mm tall";
    EXPECT_NEAR(first->size.z, 5, 1e-6);
    EXPECT_TRUE(isValidSolid(worldShape(*first)));

    auto* words = window.properties().findChild<QLineEdit*>("text");
    ASSERT_TRUE(words);
    words->setText("TEXT TEXT");
    emit words->editingFinished();
    EXPECT_EQ(only()->text, "TEXT TEXT");
    EXPECT_GT(only()->size.x, first->size.x * 1.8);
    EXPECT_NEAR(only()->size.y, first->size.y, 0.1);
    window.action("undo")->trigger();
    EXPECT_EQ(only()->text, "TEXT");

    field("letterSize")->setValue(40);
    EXPECT_NEAR(only()->size.x, first->size.x * 2, 0.1);
    EXPECT_NEAR(only()->size.y, first->size.y * 2, 0.1);
    EXPECT_NEAR(only()->size.z, first->size.z, 1e-6);
}

TEST_F(Ui, LettersKeepTheirHolesAndCanBeEngraved)
{
    const Node o = makeTextNode("O", "Arial", true);
    const Node full = [&] {
        Node box = makeShape("cube");
        box.size = {o.size.x, o.size.y, o.size.z};
        return box;
    }();
    EXPECT_TRUE(isValidSolid(worldShape(o)));
    EXPECT_LT(volume(worldShape(o)), volume(worldShape(full)) * 0.7);

    // Digits, accents, punctuation and a serif italic-ish mix all build.
    for (const char* words : {"Agj@&8%", "\u00c9l\u00e8ve #42"}) {
        SCOPED_TRACE(words);
        EXPECT_TRUE(isValidSolid(worldShape(makeTextNode(QString::fromUtf8(words), "Arial", false))));
    }
    EXPECT_THROW(makeTextNode("   ", "Arial", true), GeometryError);

    Node plate = makeShape("box");
    plate.size = {90, 30, 5};
    plate.position = {0, 0, 2.5};
    Node cut = makeTextNode("BOB", "Arial", true);
    cut.position = {0, 0, 5};
    cut.hole = true;
    const auto a = doc().add(plate), b = doc().add(cut);
    NodeId g = 0;
    const Status s = doc().group({a, b}, GroupOp::Combine, &g);
    ASSERT_TRUE(s) << s.message;
    EXPECT_LT(volume(worldShape(*doc().find(g))), 90 * 30 * 5 - 200);

    Document loaded;
    CameraState camera;
    ASSERT_TRUE(deserializeProject(serializeProject(doc(), camera), loaded, camera));
    ASSERT_TRUE(loaded.ungroup(loaded.nodes().front()->id));
    EXPECT_EQ(loaded.nodes().back()->text, "BOB");
}

TEST_F(Ui, GroupKeepsDetailedColourfulPartsTogether)
{
    Node ball = makeShape("sphere");
    Node clay = makeClayNode(blendClay({std::make_shared<Node>(ball)}, 0, 150));
    clay.color = {0, 0, 1};
    Node box = makeShape("cube");
    box.position.x = 30;
    box.color = {1, 0, 0};
    const auto a = doc().add(clay), b = doc().add(box);
    view().setView(StandardView::Top);
    view().setSelection({a, b});
    window.action("group")->trigger(); // too detailed to weld, so kept as parts
    ASSERT_EQ(doc().nodes().size(), 1u);
    EXPECT_TRUE(doc().nodes()[0]->keepsParts());

    view().setSelection({});
    QApplication::processEvents();
    const QImage image = view().grabFramebuffer();
    if (!image.isNull() && !qEnvironmentVariableIsSet("TINKERFAB_ALLOW_NO_GL")) {
        auto at = [&](const Vec3& p) {
            const QPointF q = view().project(p) * image.devicePixelRatio();
            return image.pixelColor(q.toPoint());
        };
        const QColor left = at({-4, 3, 19}), right = at({34, 3, 20});
        EXPECT_GT(left.blue(), left.red() + 40);
        EXPECT_GT(right.red(), right.blue() + 40);
    }
    // Clicking either part picks the whole group.
    click(view().project({30, 0, 20}));
    EXPECT_EQ(view().selection(), Document::Ids{doc().nodes()[0]->id});

    window.action("ungroup")->trigger();
    EXPECT_EQ(doc().nodes().size(), 2u);
    view().setSelection({doc().nodes()[0]->id, doc().nodes()[1]->id});
    window.action("groupKeep")->trigger();
    EXPECT_EQ(doc().nodes().size(), 1u);
}

TEST_F(Ui, SmoothCurveToolDrawsRoundedOutlines)
{
    SketchDialog dialog(Units::Millimeters);
    dialog.show();
    QApplication::processEvents();
    SketchCanvas& canvas = dialog.canvas();
    dialog.findChild<QPushButton*>("toolCurve")->click();
    auto at = [&](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
        QTest::mouseClick(&canvas, b, {}, canvas.toScreen({x, y}).toPoint());
    };
    for (const QPointF p : {QPointF(-10, -10), QPointF(10, -10), QPointF(10, 10), QPointF(-10, 10)})
        at(p.x(), p.y());
    canvas.grab(); // the half-drawn curve paints
    at(-10, -10);  // close
    const double round = std::abs(volume(makeExtrudedModel({canvas.outlines()}, 1, true)->brep));
    EXPECT_GT(round, 450) << "four smooth points bulge past the 400 mm\u00b2 square";
    for (const QPointF p : {QPointF(-10, -10), QPointF(10, -10), QPointF(10, 10), QPointF(-10, 10)})
        at(p.x(), p.y(), Qt::RightButton); // back to sharp corners
    EXPECT_NEAR(volume(makeExtrudedModel({canvas.outlines()}, 1, true)->brep), 400, 1);
}

TEST_F(Ui, SmoothOutlineButtonShowsOnlyForSketchedShapes)
{
    addCube();
    auto* button = window.properties().findChild<QPushButton*>("smoothOutline");
    EXPECT_TRUE(button->isHidden());
    Node n;
    n.kind = ShapeKind::Imported;
    Outline o;
    o.push_back({10, 0});
    for (int i = 0; i < 12; ++i) {
        const double a = i * kPi / 6, b = (i + 1) * kPi / 6;
        for (double t : {1.0 / 3, 2.0 / 3, 1.0})
            o.push_back({10 * (std::cos(a) + (std::cos(b) - std::cos(a)) * t),
                         10 * (std::sin(a) + (std::sin(b) - std::sin(a)) * t)});
    }
    n.model = makeExtrudedModel({{o}}, 3, true);
    n.size = n.model->size;
    n.position = {40, 0, 1.5};
    const auto id = doc().add(n);
    view().setSelection({id});
    ASSERT_FALSE(button->isHidden());
    const double before = volume(worldShape(*doc().find(id)));
    button->click();
    EXPECT_GT(volume(worldShape(*doc().find(id))), before + 3);
    doc().undo();
    EXPECT_NEAR(volume(worldShape(*doc().find(id))), before, 1e-6);
}

TEST_F(Ui, ExportRunsInTheBackgroundAndReplacesTheFile)
{
    doc().add(makeShape("cube"));
    doc().add(makeShape("sphere"));
    QTemporaryDir dir;
    for (auto [name, format] : {std::pair{"a.stl", MainWindow::Format::Stl},
                                {"a.stl", MainWindow::Format::StlText}, // overwrite
                                {"a.obj", MainWindow::Format::Obj},
                                {"a.3mf", MainWindow::Format::ThreeMf},
                                {"a.step", MainWindow::Format::Step}}) {
        const Status s = window.exportFile(doc().nodes(), dir.filePath(name), format);
        EXPECT_TRUE(s) << name << " " << s.message;
        EXPECT_GT(QFileInfo(dir.filePath(name)).size(), 100) << name;
    }
    EXPECT_TRUE(QFileInfo::exists(dir.filePath("a.mtl")));
    // Nothing to export: say so and keep what is already there.
    const auto before = QFileInfo(dir.filePath("a.stl")).size();
    EXPECT_FALSE(window.exportFile({}, dir.filePath("a.stl"), MainWindow::Format::Stl));
    EXPECT_EQ(QFileInfo(dir.filePath("a.stl")).size(), before);
    // No scratch folders left behind.
    EXPECT_TRUE(QDir(dir.path()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
}

TEST_F(Ui, MeasuringCatchesCornersAndReadsTheDistance)
{
    addCube();
    view().setView(StandardView::Top);
    window.action("measure")->trigger();
    EXPECT_TRUE(view().measuring());
    // A few pixels off still catches the corner.
    click(view().project({-10, -10, 20}) + QPointF(3, -4));
    click(view().project({10, 10, 20}) + QPointF(-4, 2));
    ASSERT_TRUE(view().measuredDistance());
    EXPECT_NEAR(*view().measuredDistance(), std::hypot(20.0, 20.0), 1e-4);
    EXPECT_EQ(view().measurePoints()[0].kind, "Corner");
    EXPECT_NEAR(view().measurePoints()[0].position.z, 20, 1e-4) << "the visible corner";
    EXPECT_EQ(only()->position.x, 0) << "measuring must not move anything";

    // Changing the scene throws the stale measurement away.
    QTest::keyClick(&view(), Qt::Key_Right);
    EXPECT_FALSE(view().measuredDistance());
    QTest::keyClick(&view(), Qt::Key_Escape);
    EXPECT_FALSE(view().measuring());
    EXPECT_FALSE(window.action("measure")->isChecked());
}

TEST_F(Ui, DraggedObjectsLineUpWithOthersUnlessAltIsHeld)
{
    Node wide = makeShape("cube");
    wide.size = {20.5, 20, 20};
    doc().add(wide);
    const auto b = addCube(50, 0);
    view().setView(StandardView::Top);
    const QPointF from = view().project({50, 0, 20}), to = view().project({20.9, 0, 20});

    mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    EXPECT_FALSE(view().guides().empty());
    mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    EXPECT_TRUE(view().guides().empty());
    EXPECT_NEAR(doc().find(b->id)->position.x, 20.25, 1e-6) << "faces touch exactly";

    window.action("undo")->trigger();
    view().setSelection({b->id});
    drag(from, to, Qt::AltModifier);
    EXPECT_NEAR(doc().find(b->id)->position.x, 21, 1e-6) << "grid only";
}

TEST_F(Ui, ImportingSeveralObjectsKeepsTheirLayoutAsOneUndoStep)
{
    QTemporaryDir dir;
    Node a = makeShape("cube"), b = makeShape("cube");
    b.position.x = 50;
    const QString path = dir.filePath("pair.3mf");
    export3mf({std::make_shared<Node>(a), std::make_shared<Node>(b)},
              path.toStdString());
    ASSERT_TRUE(window.importModel(path));
    ASSERT_EQ(doc().nodes().size(), 2u);
    EXPECT_EQ(view().selection().size(), 2u);
    EXPECT_NEAR(doc().nodes()[1]->position.x - doc().nodes()[0]->position.x, 50, 1e-3);
    window.action("undo")->trigger();
    EXPECT_TRUE(doc().nodes().empty());
}

TEST_F(Ui, SlowGroupingShowsACancelBoxAndCancellingChangesNothing)
{
    // Enough curved holes that combining takes comfortably longer than a poll.
    const auto plate = addCube();
    Document::Ids ids{plate->id};
    for (int x = -6; x <= 6; x += 3)
        for (int y = -6; y <= 6; y += 3) {
            Node pin = makeShape("sphere");
            pin.size = {2.5, 2.5, 2.5};
            pin.position = {double(x), double(y), 20};
            pin.hole = true;
            ids.insert(doc().add(pin));
        }
    const auto before = doc().nodes();
    view().setSelection(ids);
    window.slowGroupDelayMs = 0;

    bool seen = false;
    QTimer press;
    QObject::connect(&press, &QTimer::timeout, [&] {
        if (auto* box = window.findChild<QProgressDialog*>("combining")) {
            seen = true;
            press.stop();
            box->cancel();
        }
    });
    press.start(1);
    window.action("group")->trigger();
    EXPECT_TRUE(seen);
    EXPECT_EQ(doc().nodes(), before);

    // Left alone, it finishes.
    window.action("group")->trigger();
    EXPECT_EQ(doc().nodes().size(), 1u);
}

TEST_F(Ui, SplitDialogCutsTheSelectionWhereAsked)
{
    addCube();
    QTimer::singleShot(100, [&] {
        auto* dialog = window.findChild<QDialog*>("split");
        ASSERT_TRUE(dialog);
        dialog->findChild<QComboBox*>("splitAxis")->setCurrentIndex(2);
        dialog->findChild<QDoubleSpinBox*>("splitAt")->setValue(5);
        dialog->accept();
    });
    window.action("split")->trigger();
    ASSERT_EQ(doc().nodes().size(), 2u);
    EXPECT_NEAR(worldBounds(*doc().nodes()[0]).max.z, 5, 1e-6);
    EXPECT_NEAR(worldBounds(*doc().nodes()[1]).min.z, 5, 1e-6);
    EXPECT_EQ(view().selection(), (Document::Ids{doc().nodes()[1]->id}));
}

TEST_F(Ui, ClickingAnEdgeAndApplyingRoundsOnlyThatEdge)
{
    addCube();
    auto* advanced = &window.advanced();
    advanced->findChild<QPushButton*>("pickEdges")->click();
    ASSERT_TRUE(view().pickingEdges());
    EXPECT_TRUE(view().handles().empty() || view().pickingEdges());
    ASSERT_EQ(view().edgeLines().size(), 12u);
    // The middle of a top edge, which nothing can hide.
    const EdgeLine* top = nullptr;
    for (const EdgeLine& e : view().edgeLines())
        if (e.points.front().z > 19 && e.points.back().z > 19)
            top = &e;
    ASSERT_TRUE(top);
    click(view().project((top->points.front() + top->points.back()) * 0.5));
    ASSERT_EQ(view().pickedEdges(), (std::vector<int>{top->index}));
    advanced->findChild<QComboBox*>("edgeStyle")->setCurrentIndex(1);
    auto* size = advanced->findChild<QDoubleSpinBox*>("edgeSize");
    size->setValue(4);
    advanced->findChild<QPushButton*>("applyEdges")->click();
    EXPECT_FALSE(view().pickingEdges()) << "the object changed";
    EXPECT_NEAR(volume(worldShape(*only())), 8000 - 8 * 20, 1e-3);
    doc().undo();
    EXPECT_NEAR(volume(worldShape(*only())), 8000, 1e-6);
}

TEST_F(Ui, HollowAndPatternButtonsWork)
{
    addCube();
    window.advanced().findChild<QPushButton*>("hollow")->click();
    EXPECT_NEAR(volume(worldShape(*only())), 8000 - 16 * 16 * 18, 1e-2);
    window.advanced().findChild<QSpinBox*>("countX")->setValue(4);
    window.advanced().findChild<QPushButton*>("repeat")->click();
    EXPECT_EQ(doc().nodes().size(), 4u);
    EXPECT_EQ(view().selection().size(), 4u);
    doc().undo();
    EXPECT_EQ(doc().nodes().size(), 1u);
}

TEST_F(Ui, ScrewsAreMadeFromPresetsAndCanBeEdited)
{
    auto& panel = window.advanced();
    auto* preset = panel.findChild<QComboBox*>("threadPreset");
    preset->setCurrentText("M8");
    emit preset->activated(preset->currentIndex());
    EXPECT_NEAR(panel.threadSpec().pitch, 1.25, 1e-9);
    EXPECT_NEAR(panel.threadSpec().headWidth, 13, 1e-9);
    panel.findChild<QPushButton*>("addThread")->click();
    ASSERT_TRUE(only()->thread);
    EXPECT_NEAR(only()->size.z, 20 + 8 * 0.65, 1e-3);

    panel.findChild<QDoubleSpinBox*>("threadLength")->setValue(30);
    panel.findChild<QPushButton*>("updateThread")->click();
    EXPECT_NEAR(only()->size.z, 30 + 8 * 0.65, 1e-3);
    EXPECT_NEAR(worldBounds(*only()).min.z, 0, 1e-3);

    // Inches show inches, and keep the same real size.
    doc().units = Units::Inches;
    panel.refresh();
    EXPECT_NEAR(panel.findChild<QDoubleSpinBox*>("threadLength")->value(), 30 / 25.4, 1e-3);
    EXPECT_NEAR(panel.threadSpec().length, 30, 1e-9);
}

TEST_F(Ui, DrawingInTheSketchWindowMakesASolid)
{
    QTimer::singleShot(150, [&] {
        auto* dialog = window.findChild<SketchDialog*>("sketch");
        ASSERT_TRUE(dialog);
        SketchCanvas& canvas = dialog->canvas();
        auto press = [&](const QPointF& mm) {
            const QPointF at = canvas.toScreen(mm);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent e(type, at, canvas.mapToGlobal(at), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier);
                QApplication::sendEvent(&canvas, &e);
            }
        };
        dialog->accept(); // nothing drawn yet: stays open
        EXPECT_TRUE(dialog->isVisible());
        for (const QPointF p : {QPointF(0, 0), QPointF(30, 0), QPointF(30, 20), QPointF(0, 20),
                                QPointF(0, 0)})
            press(p);
        dialog->accept();
    });
    window.sketch();
    ASSERT_EQ(doc().nodes().size(), 1u);
    EXPECT_NEAR(volume(worldShape(*only())), 30 * 20 * 10, 1e-3);
}

TEST_F(Ui, TypingExactValuesChangesTheModel)
{
    addCube();
    field("width")->setValue(42.5);
    EXPECT_EQ(only()->size.x, 42.5);
    field("z")->setValue(5);
    EXPECT_NEAR(worldBounds(*only()).min.z, 5, 1e-6);
    field("rz")->setValue(30);
    EXPECT_EQ(only()->rotation.z, 30);
    window.properties().findChild<QCheckBox*>("lockProportions")->setChecked(true);
    field("height")->setValue(40);
    EXPECT_NEAR(only()->size.x, 85, 1e-9);
}

TEST_F(Ui, ClickingASizeLabelLetsYouTypeTheSize)
{
    addCube();
    const auto labels = view().dimensionLabels();
    ASSERT_EQ(labels.size(), 3u);
    auto labelFor = [&](int axis) {
        for (const auto& label : view().dimensionLabels())
            if (label.axis == axis)
                return label;
        ADD_FAILURE() << "no label for axis " << axis;
        return DimensionLabel{axis, {}, {}};
    };
    // The height number must sit beside the handle that changes the height.
    EXPECT_EQ(labelFor(2).text, "Height 20 mm");
    EXPECT_LT(QLineF(labelFor(2).rect.center(), handle(HandleType::Height).screen).length(), 90);
    for (const auto& label : labels)
        for (const Handle& h : view().handles())
            EXPECT_FALSE(label.rect.contains(h.screen)) << "a handle covers a size label";

    click(labelFor(0).rect.center());
    QLineEdit* editor = view().dimensionEditor();
    ASSERT_TRUE(editor && editor->isVisible());
    editor->setText("35");
    QTest::keyClick(editor, Qt::Key_Return);
    EXPECT_EQ(only()->size.x, 35);
    EXPECT_FALSE(editor->isVisible());

    click(labelFor(2).rect.center());
    ASSERT_TRUE(editor->isVisible());
    EXPECT_EQ(editor->text(), "20 mm");
    editor->setText("1 in");
    QTest::keyClick(editor, Qt::Key_Return);
    EXPECT_NEAR(only()->size.z, 25.4, 1e-9);
    EXPECT_NEAR(worldBounds(*only()).min.z, 0, 1e-9);

    view().editDimension(1);
    editor->setText("99");
    QTest::keyClick(editor, Qt::Key_Escape);
    EXPECT_EQ(only()->size.y, 20);
    EXPECT_EQ(view().selection().size(), 1u);
}

TEST_F(Ui, ShowsAndSetsTheSpaceUnderAHole)
{
    Node box = makeShape("cube");
    box.size = {60, 60, 20};
    box.position = {0, 0, 10};
    doc().add(box);
    Node hole = makeShape("cube");
    hole.hole = true;
    hole.size = {40, 40, 30};
    hole.position = {0, 0, 20}; // underside 5 mm up
    const NodeId id = doc().add(hole);
    view().setSelection({id});

    auto label = [&] {
        for (const auto& l : view().dimensionLabels())
            if (l.axis == kGapLabel)
                return l.text;
        return QString();
    };
    EXPECT_EQ(label(), "Under hole 5 mm");
    view().editDimension(kGapLabel);
    ASSERT_TRUE(view().dimensionEditor());
    EXPECT_EQ(view().dimensionEditor()->text(), "5 mm");
    view().dimensionEditor()->setText("2");
    QTest::keyClick(view().dimensionEditor(), Qt::Key_Return);
    EXPECT_NEAR(worldBounds(*doc().find(id)).min.z, 2, 1e-9);
    EXPECT_NEAR(doc().find(id)->size.z, 30, 1e-9) << "moved, not stretched";
    EXPECT_EQ(label(), "Under hole 2 mm");

    // The same hole away from any solid reports its height above the floor.
    ASSERT_TRUE(doc().edit({id}, [](Node& n) { n.position.x = 200; }));
    EXPECT_EQ(label(), "Above floor 2 mm");
    ASSERT_TRUE(doc().edit({id}, [](Node& n) { n.position.z = 15; }));
    EXPECT_EQ(label(), "") << "resting on the floor";
}

TEST_F(Ui, AddKnurlButtonCutsTheSelectedRoundObject)
{
    const NodeId id = doc().add(makeShape("cylinder"));
    view().setSelection({id});
    auto* panel = &window.advanced();
    panel->refresh();
    panel->findChild<QSpinBox*>("knurlCount")->setValue(16);
    auto* button = panel->findChild<QPushButton*>("addKnurl");
    ASSERT_TRUE(button->isEnabled());
    window.slowGroupDelayMs = 60000; // wait for it, without the Cancel box
    button->click();
    ASSERT_TRUE(doc().find(id));
    EXPECT_EQ(doc().find(id)->kind, ShapeKind::Imported);
    EXPECT_LT(volume(worldShape(*doc().find(id))), 3.14159 * 100 * 20 - 50);
    doc().undo();
    EXPECT_EQ(doc().find(id)->kind, ShapeKind::Cylinder);
}

TEST_F(Ui, TexturesGoOnTopOfTheSelectedPart)
{
    Node plate = makeShape("box"); // 40 x 25 x 12
    plate.position = {50, -20, 6};
    view().setSelection({doc().add(plate)});
    auto& panel = window.texturePanel();
    auto* types = panel.findChild<QListWidget*>("textureType");
    for (int type = 0; type < types->count(); ++type) {
        SCOPED_TRACE(type);
        view().setSelection({doc().nodes()[0]->id});
        types->setCurrentRow(type);
        const auto before = doc().nodes().size();
        panel.findChild<QPushButton*>("addTexture")->click();
        ASSERT_EQ(doc().nodes().size(), before + 1);
        const Bounds b = worldBounds(*doc().nodes().back());
        EXPECT_NEAR(b.center().x, 50, 2);
        EXPECT_NEAR(b.center().y, -20, 2);
        EXPECT_LT(b.min.z, 12) << "reaches into the part";
        EXPECT_GT(b.max.z, 12) << "and out of its top";
        EXPECT_EQ(view().selection(), (Document::Ids{doc().nodes().back()->id}));
    }
}

TEST_F(Ui, UnitsOnlyChangeTheDisplay)
{
    addCube();
    doc().units = Units::Inches;
    window.properties().refresh();
    EXPECT_NEAR(field("width")->value(), 20 / 25.4, 1e-3);
    EXPECT_EQ(only()->size.x, 20);
    field("width")->setValue(1);
    EXPECT_NEAR(only()->size.x, 25.4, 1e-9);
}

TEST_F(Ui, HolePlusGroupCutsAndUngroupRestores)
{
    const auto block = addCube();
    Node pin = makeShape("cylinder");
    pin.size = {8, 8, 40};
    pin.position.z = 10;
    pin.hole = true;
    const NodeId hole = doc().add(pin);
    view().setSelection({block->id, hole});
    window.action("group")->trigger();
    ASSERT_EQ(doc().nodes().size(), 1u);
    EXPECT_NEAR(volume(worldShape(*only())), 8000 - kPi * 16 * 20, 1e-3);
    EXPECT_TRUE(window.action("ungroup")->isEnabled());
    window.action("ungroup")->trigger();
    EXPECT_EQ(doc().nodes().size(), 2u);
    EXPECT_EQ(view().selection().size(), 2u);
}

TEST_F(Ui, DuplicateCopyPasteDelete)
{
    addCube();
    window.action("duplicate")->trigger();
    EXPECT_EQ(doc().nodes().size(), 2u);
    window.action("copy")->trigger();
    window.action("paste")->trigger();
    EXPECT_EQ(doc().nodes().size(), 3u);
    window.action("selectAll")->trigger();
    window.action("delete")->trigger();
    EXPECT_TRUE(doc().nodes().empty());
    EXPECT_TRUE(view().selection().empty());
}

TEST_F(Ui, ObjectTreeStaysInStepWithTheViewport)
{
    const auto a = addCube(-30, 0);
    addCube(30, 0);
    ObjectTree& tree = window.objectTree();
    ASSERT_EQ(tree.topLevelItemCount(), 2);
    EXPECT_FALSE(tree.topLevelItem(0)->isSelected());
    EXPECT_TRUE(tree.topLevelItem(1)->isSelected());
    tree.topLevelItem(1)->setSelected(false);
    tree.topLevelItem(0)->setSelected(true);
    EXPECT_EQ(view().selection(), (Document::Ids{a->id}));

    tree.topLevelItem(0)->setCheckState(1, Qt::Unchecked);
    QApplication::processEvents();
    EXPECT_FALSE(doc().nodes()[0]->visible);
    EXPECT_TRUE(view().selection().empty());
}

TEST_F(Ui, SidePanelsAreFixedTabs)
{
    for (QDockWidget* d : window.findChildren<QDockWidget*>())
        EXPECT_EQ(d->features(), QDockWidget::NoDockWidgetFeatures) << d->objectName().toStdString();
    auto* tabs = window.findChild<QTabWidget*>("sideTabs");
    ASSERT_TRUE(tabs);
    EXPECT_EQ(tabs->tabText(0), "Properties");
    EXPECT_EQ(tabs->tabText(1), "Advanced");
    EXPECT_FALSE(tabs->isTabVisible(2));
    window.action("objectsList")->trigger();
    EXPECT_EQ(tabs->currentWidget(), &window.objectTree());

    // Leaving the Advanced tab ends edge picking.
    addCube();
    tabs->setCurrentIndex(1);
    window.advanced().findChild<QPushButton*>("pickEdges")->click();
    ASSERT_TRUE(view().pickingEdges());
    tabs->setCurrentIndex(0);
    EXPECT_FALSE(view().pickingEdges());
}

TEST_F(Ui, ShapesBlendIntoClayAndStrokesSculptItOneUndoEach)
{
    addCube(-6, 0);
    addCube(6, 0);
    view().setSelection({doc().nodes()[0]->id, doc().nodes()[1]->id});
    auto& panel = window.sculptPanel();
    auto* left = window.findChild<QTabWidget*>("leftTabs");
    ASSERT_EQ(left->tabText(1), "Sculpt");
    left->setCurrentIndex(1);
    panel.findChild<QPushButton*>("makeClay")->click();
    ASSERT_EQ(doc().nodes().size(), 1u);
    ASSERT_TRUE(only()->clay);
    const double blended = volume(worldShape(*only()));
    EXPECT_GT(blended, 32 * 20 * 20 * 0.9);

    panel.findChild<QPushButton*>("sculpt")->click();
    ASSERT_TRUE(view().sculpting());
    view().setView(StandardView::Top);
    const auto size = [&] { return worldBounds(*only()).max.z; };
    const double top = size();
    drag(view().project({-8, 0, 20}), view().project({-4, 0, 20}));
    EXPECT_GT(size(), top + 0.2);
    EXPECT_TRUE(only()->model->watertight);
    EXPECT_TRUE(view().sculpting()) << "a stroke does not end sculpting";

    window.action("undo")->trigger();
    EXPECT_NEAR(size(), top, 1e-3);
    EXPECT_TRUE(view().sculpting()) << "undo keeps sculpting";
    window.action("redo")->trigger();
    EXPECT_GT(size(), top + 0.2);

    // A small crease brush splits the skin where it is drawn, as one undo step.
    const auto triangles = [&] { return only()->model->triangles.size(); };
    const auto coarse = triangles();
    panel.findChild<QPushButton*>("brushCrease")->click();
    auto* brushSize = panel.findChild<QDoubleSpinBox*>("brushSize");
    brushSize->setValue(brushSize->value() / 4);
    EXPECT_EQ(view().sculptSettings().brush, Brush::Crease);
    EXPECT_TRUE(view().sculptSettings().addDetail);
    drag(view().project({-4, -3, 20}), view().project({4, -3, 20}));
    EXPECT_GT(triangles(), coarse + 100);
    EXPECT_TRUE(only()->model->watertight);
    window.action("undo")->trigger();
    EXPECT_EQ(triangles(), coarse);
    panel.findChild<QCheckBox*>("sculptAddDetail")->click();
    drag(view().project({-4, -3, 20}), view().project({4, -3, 20}));
    EXPECT_EQ(triangles(), coarse) << "switched off, brushing keeps the triangles";
    window.action("undo")->trigger();

    panel.findChild<QPushButton*>("evenOut")->click();
    EXPECT_TRUE(view().sculpting());
    panel.findChild<QPushButton*>("sculpt")->click();
    EXPECT_FALSE(view().sculpting());

    window.action("undo")->trigger(); // even out
    window.action("undo")->trigger(); // the stroke
    window.action("undo")->trigger(); // the blend
    EXPECT_EQ(doc().nodes().size(), 2u);
}

TEST_F(Ui, UndoDuringADragStopsTheDrag)
{
    addCube();
    view().setView(StandardView::Top);
    const QPointF from = view().project({0, 0, 20});
    mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, view().project({20, 0, 20}), Qt::NoButton, Qt::LeftButton);
    window.action("undo")->trigger(); // undoes the add; the drag is cancelled
    mouse(QEvent::MouseMove, view().project({30, 0, 20}), Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoButton);
    EXPECT_TRUE(doc().nodes().empty());
    EXPECT_FALSE(doc().inInteraction());
}

TEST_F(Ui, SavedProjectOpensInAnotherWindow)
{
    QTemporaryDir dir;
    addCube(15, 5);
    const QString path = dir.filePath("two words ü.cadproj");
    ASSERT_TRUE(saveProject(doc(), view().camera(), std::filesystem::path(path.toStdU16String())));
    MainWindow other;
    ASSERT_TRUE(other.openFile(path));
    ASSERT_EQ(other.document().nodes().size(), 1u);
    EXPECT_EQ(other.document().nodes()[0]->position.x, 15);
    EXPECT_FALSE(other.document().isModified());
}

TEST_F(Ui, ViewportRendersTheSceneWithOpenGL)
{
    view().setView(StandardView::Top);
    const QImage empty = view().grabFramebuffer();
    addCube();
    const QImage image = view().grabFramebuffer();
    // Only machines declared to lack a GPU (Windows CI) may skip this.
    if (!view().renderingAvailable() && qEnvironmentVariableIsSet("TINKERFAB_ALLOW_NO_GL"))
        GTEST_SKIP() << "OpenGL 3.3 is not available on this machine";
    ASSERT_TRUE(view().renderingAvailable());
    ASSERT_FALSE(image.isNull());
    const QPointF at = view().project({3, 3, 20}) * image.devicePixelRatio();
    const QColor pixel = image.pixelColor(at.toPoint());
    EXPECT_GT(pixel.red(), 120) << "the red cube should be drawn here";
    EXPECT_LT(pixel.blue(), 100);
    EXPECT_NE(pixel, empty.pixelColor(at.toPoint()));
}

TEST_F(Ui, BackgroundColourCanBeChangedAndIsRemembered)
{
    QMenu* menu = window.findChild<QMenu*>("backgrounds");
    ASSERT_TRUE(menu);
    auto choose = [menu](const QString& name) {
        for (QAction* a : menu->actions())
            if (a->text() == name)
                a->trigger();
    };
    choose("Black");
    EXPECT_EQ(view().background(), QColor(12, 13, 15));
    MainWindow other;
    EXPECT_EQ(other.viewport().background(), QColor(12, 13, 15));
    choose("Gunmetal");
    EXPECT_EQ(view().background(), Viewport::defaultBackground());
}

TEST_F(Ui, AutosaveWritesAndClearsARecoveryFile)
{
    QTemporaryDir dir;
    MainWindow other(dir.path());
    other.document().add(makeShape("cube"));
    other.autosave();
    EXPECT_EQ(QDir(dir.path()).entryList({"*.cadproj"}).size(), 1);
    other.document().markSaved();
    other.autosave();
    EXPECT_TRUE(QDir(dir.path()).entryList({"*.cadproj"}).isEmpty());
}

// ---- The AI connection ----

using AiJson = tf::mcp::Json;

// Send one line to the protocol server and read the answer.
AiJson ask(tf::mcp::Server& server, const AiJson& message)
{
    const auto reply = server.handle(message.dump());
    return reply ? AiJson::parse(*reply) : AiJson();
}

TEST(Mcp, SpeaksBothTheHandshakeAndTheStatelessProtocol)
{
    std::string called;
    tf::mcp::Server server([&](const std::string& tool, const AiJson&) {
        called = tool;
        return tf::mcp::textResult("ok");
    });
    const auto init = ask(server, {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                                   {"params", {{"protocolVersion", "2025-06-18"}}}});
    EXPECT_EQ(init["result"]["protocolVersion"], "2025-06-18");
    EXPECT_FALSE(server.handle(
        AiJson{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}.dump()));
    const auto list = ask(server, {{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
    ASSERT_GT(list["result"]["tools"].size(), 20u);
    EXPECT_FALSE(list["result"].contains("resultType"));
    for (const auto& tool : list["result"]["tools"])
        EXPECT_EQ(tool["inputSchema"]["type"], "object") << tool["name"];

    const AiJson meta{{"io.modelcontextprotocol/protocolVersion", "2026-07-28"}};
    const auto found = ask(server, {{"jsonrpc", "2.0"}, {"id", 3}, {"method", "server/discover"},
                                    {"params", {{"_meta", meta}}}});
    EXPECT_EQ(found["result"]["resultType"], "complete");
    EXPECT_EQ(found["result"]["supportedVersions"][0], "2026-07-28");
    const auto done = ask(server, {{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/call"},
                                   {"params", {{"_meta", meta}, {"name", "get_scene"}}}});
    EXPECT_EQ(done["result"]["resultType"], "complete");
    EXPECT_EQ(called, "get_scene");

    const auto old = ask(server, {{"jsonrpc", "2.0"}, {"id", 5}, {"method", "tools/list"},
                                  {"params", {{"_meta",
                                      {{"io.modelcontextprotocol/protocolVersion", "1900-01-01"}}}}}});
    EXPECT_EQ(old["error"]["code"], -32022);
    EXPECT_EQ(ask(server, {{"jsonrpc", "2.0"}, {"id", 6}, {"method", "nope"}})["error"]["code"],
              -32601);
    EXPECT_EQ(ask(server, {{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/call"},
                           {"params", {{"name", "format_disk"}}}})["error"]["code"],
              -32602);
    EXPECT_EQ(AiJson::parse(*server.handle("{oops"))["error"]["code"], -32700);
}

std::string textOf(const AiJson& result) { return result["content"][0].value("text", ""); }

TEST_F(Ui, AiBuildsWithUndoableEditsAndIsToldWhatWentWrong)
{
    AiLink& ai = window.aiLink();
    EXPECT_FALSE(ai.listening()) << "off until the person turns it on";
    auto run = [&](const char* tool, AiJson args = AiJson::object()) {
        return ai.run(tool, args);
    };
    ASSERT_FALSE(run("add_shape", {{"shape", "cube"}, {"width", 30}, {"x", 5}, {"z", 2}})
                     .value("isError", true));
    const NodeId cube = only()->id;
    EXPECT_NEAR(worldBounds(*only()).size().x, 30, 1e-6);
    EXPECT_NEAR(worldBounds(*only()).min.z, 2, 1e-6);
    ASSERT_FALSE(run("add_shape", {{"shape", "cylinder"}, {"x", 5}, {"width", 8}, {"depth", 8},
                                   {"height", 40}, {"z", -5}, {"hole", true}})
                     .value("isError", true));
    const NodeId drill = doc().nodes()[1]->id;
    ASSERT_FALSE(run("group_objects", {{"ids", {cube, drill}}}).value("isError", true));
    ASSERT_EQ(doc().nodes().size(), 1u);
    window.action("undo")->trigger();
    EXPECT_EQ(doc().nodes().size(), 2u) << "one step per AI action";

    EXPECT_TRUE(run("update_object", {{"id", 999}})["isError"]);
    EXPECT_TRUE(run("add_shape", {{"shape", "cube"}, {"width", -1}})["isError"]);
    EXPECT_TRUE(run("add_shape", {{"shape", "cube"}, {"width", "wide"}})["isError"]);
    EXPECT_TRUE(run("add_sketch", {{"points", 3}})["isError"]);
    EXPECT_EQ(doc().nodes().size(), 2u);

    doc().edit({cube}, [](Node& n) { n.locked = true; });
    EXPECT_TRUE(run("delete_objects", {{"ids", {cube}}})["isError"]);
    EXPECT_TRUE(run("update_object", {{"id", cube}, {"x", 50}})["isError"]);
    EXPECT_EQ(doc().nodes().size(), 2u);
}

TEST_F(Ui, AiBlendsAndSculptsClay)
{
    addCube(-6, 0);
    addCube(6, 0);
    AiLink& ai = window.aiLink();
    ASSERT_FALSE(ai.run("blend_clay", {{"ids", {doc().nodes()[0]->id, doc().nodes()[1]->id}}})
                     .value("isError", true));
    ASSERT_TRUE(only()->clay);
    const double top = worldBounds(*only()).max.z;
    const auto result = ai.run(
        "sculpt", {{"id", only()->id},
                   {"strokes", {{{"brush", "grab"}, {"point", {-8, 0, 20}}, {"to", {-8, 0, 28}},
                                 {"radius", 5}}}}});
    ASSERT_FALSE(result.value("isError", true)) << textOf(result);
    EXPECT_GT(worldBounds(*only()).max.z, top + 3);

    // A line drawn with a small crease brush gives the skin more triangles there.
    const auto count = [&] { return only()->model->triangles.size(); };
    const auto before = count();
    const auto line = ai.run(
        "sculpt", {{"id", only()->id},
                   {"strokes", {{{"brush", "crease"}, {"point", {-5, -10, 10}},
                                 {"to", {5, -10, 10}}, {"radius", 1}}}}});
    ASSERT_FALSE(line.value("isError", true)) << textOf(line);
    EXPECT_GT(count(), before + 200);
    EXPECT_TRUE(only()->model->watertight);
}

TEST_F(Ui, AiSavesOnlyNewFilesInItsOwnFolder)
{
    QTemporaryDir dir;
    AiLink& ai = window.aiLink();
    ai.outputFolder = dir.filePath("out");
    addCube();
    for (int i = 0; i < 2; ++i)
        ASSERT_FALSE(ai.run("export_model", {{"file_name", "../..\\part"}, {"format", "stl"}})
                         .value("isError", true));
    ASSERT_FALSE(ai.run("save_project", {{"file_name", "part"}}).value("isError", true));
    EXPECT_EQ(QDir(ai.outputFolder).entryList(QDir::Files, QDir::Name),
              (QStringList{"part 2.stl", "part.cadproj", "part.stl"}));
    EXPECT_EQ(QDir(dir.path()).entryList(QDir::Files).size(), 0);
    EXPECT_TRUE(ai.run("export_model", {{"file_name", "//"}, {"format", "stl"}})["isError"]);
}

TEST_F(Ui, AiAppReachesTheOpenWindowThroughTheHelper)
{
#ifdef Q_OS_WIN
    qputenv("TINKERFAB_AI_LINK",
            "tinkerfab-test-" + QByteArray::number(QCoreApplication::applicationPid()));
#else
    QTemporaryDir socketDir("/tmp/tfai-XXXXXX"); // socket paths must be short
    qputenv("TINKERFAB_AI_LINK", socketDir.filePath("s").toUtf8());
#endif
    QProcess helper;
    helper.start(TINKERFAB_MCP_HELPER, QStringList{});
    ASSERT_TRUE(helper.waitForStarted(10000)) << helper.errorString().toStdString();
    auto call = [&](int id) {
        const AiJson request{{"jsonrpc", "2.0"}, {"id", id}, {"method", "tools/call"},
                             {"params", {{"name", "add_shape"},
                                         {"arguments", {{"shape", "sphere"}}}}}};
        helper.write(QByteArray::fromStdString(request.dump()) + "\n");
        QElapsedTimer timer;
        timer.start();
        while (!helper.canReadLine() && timer.elapsed() < 30000) {
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            helper.waitForReadyRead(10);
        }
        return AiJson::parse(helper.readLine().toStdString(), nullptr, false);
    };
    auto reply = call(1); // the window is not listening yet
    ASSERT_TRUE(reply.is_object());
    EXPECT_TRUE(reply["result"]["isError"]);
    EXPECT_TRUE(doc().nodes().empty());

    window.action("allowAi")->setChecked(true);
    ASSERT_TRUE(window.aiLink().listening());
    reply = call(2);
    ASSERT_TRUE(reply.is_object());
    EXPECT_FALSE(reply["result"]["isError"]) << reply.dump();
    EXPECT_EQ(doc().nodes().size(), 1u);

    window.action("allowAi")->setChecked(false);
    EXPECT_FALSE(window.aiLink().listening());
    reply = call(3);
    EXPECT_TRUE(reply["result"]["isError"]);
    EXPECT_EQ(doc().nodes().size(), 1u);
    helper.closeWriteChannel();
    EXPECT_TRUE(helper.waitForFinished(10000));
    qunsetenv("TINKERFAB_AI_LINK");
}

TEST(AiSetup, FindsEveryPlaceClaudeKeepsSettingsOnWindows)
{
    QTemporaryDir dir;
    const QString roaming = dir.filePath("Roaming"), local = dir.filePath("Local");
    EXPECT_TRUE(windowsClaudeConfigFiles(roaming, local).isEmpty());
    const QStringList folders{local + "/Claude-Data/claude_pzs8sxrjxfjjc", roaming + "/Claude",
                              local + "/Packages/Claude_pzs8sxrjxfjjc/LocalCache/Roaming/Claude"};
    for (const QString& f : folders)
        ASSERT_TRUE(QDir().mkpath(f));
    QStringList expected;
    for (const QString& f : folders)
        expected << f + "/claude_desktop_config.json";
    EXPECT_EQ(windowsClaudeConfigFiles(roaming, local), expected);
}

TEST(AiSetup, AddsItselfWithoutDisturbingOtherSettings)
{
    QTemporaryDir dir;
    const QString path = dir.filePath("claude_desktop_config.json");
    auto read = [](const QString& p) {
        QFile f(p);
        EXPECT_TRUE(f.open(QIODevice::ReadOnly));
        return f.readAll();
    };
    auto write = [&](const QByteArray& text) {
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    };
    const QByteArray before = R"({"theme":"dark","mcpServers":{"other":{"command":"x"}}})";
    write(before);
    ASSERT_TRUE(addToConfig(path));
    const auto all = QJsonDocument::fromJson(read(path)).object();
    EXPECT_EQ(all["theme"].toString(), "dark");
    EXPECT_EQ(all["mcpServers"].toObject()["other"].toObject()["command"].toString(), "x");
    EXPECT_TRUE(all["mcpServers"].toObject().contains("tinkerfab"));
    EXPECT_EQ(read(path + ".backup"), before);

    write("{not json");
    EXPECT_FALSE(addToConfig(path));
    EXPECT_EQ(read(path), "{not json");
    ASSERT_TRUE(addToConfig(dir.filePath("new.json")));
}

int main(int argc, char** argv)
{
    // The same surface format as the application, so the real GL path runs.
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    QApplication::setOrganizationName("TinkerFabTests");
    QApplication::setApplicationName("TinkerFabTests");
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
