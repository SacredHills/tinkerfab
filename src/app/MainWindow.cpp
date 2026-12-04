#include "app/MainWindow.h"

#include "app/AiLink.h"
#include "app/AiSetup.h"
#include "app/Icons.h"
#include "app/ObjectTree.h"
#include "app/AdvancedPanel.h"
#include "app/PropertiesPanel.h"
#include "app/SketchDialog.h"
#include "app/SculptPanel.h"
#include "app/TexturePanel.h"
#include "app/ShapeLibrary.h"

#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QPushButton>
#include <QEventLoop>
#include <QProgressDialog>
#include <QFileDialog>
#include <QDragEnterEvent>
#include <QInputDialog>
#include <QMimeData>
#include <QTimer>
#include <QUrl>
#include "core/Import.h"
#include "core/Shaping.h"
#include "core/ThreeMf.h"
#include <Standard_Failure.hxx>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace tf {

namespace {
std::filesystem::path toPath(const QString& s) { return std::filesystem::path(s.toStdU16String()); }

const double kSnapSteps[] = {0, 0.1, 0.5, 1, 2, 5, 10};
} // namespace

MainWindow::MainWindow(const QString& recoveryDir, QWidget* parent) : QMainWindow(parent)
{
    resize(1280, 800);
    viewport_ = new Viewport(doc_);
    setCentralWidget(viewport_);

    library_ = new ShapeLibrary;
    properties_ = new PropertiesPanel(doc_, *viewport_);
    advanced_ = new AdvancedPanel(doc_, *viewport_);
    tree_ = new ObjectTree(doc_, *viewport_);
    sculpt_ = new SculptPanel(doc_, *viewport_);
    // The panels are fixed in place: they cannot be dragged, floated or closed.
    auto dock = [this](const QString& title, const char* name, QWidget* w, Qt::DockWidgetArea area) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        d->setFeatures(QDockWidget::NoDockWidgetFeatures);
        addDockWidget(area, d);
        return d;
    };
    // Each side is a set of tabs, which serve as its heading.
    auto tabbed = [](const char* name, int width) {
        auto* t = new QTabWidget;
        t->setObjectName(name);
        t->setDocumentMode(true);
        t->tabBar()->setExpanding(true);
        t->setFixedWidth(width);
        return t;
    };
    auto* left = tabbed("leftTabs", 230);
    left->addTab(library_, "Shapes");
    left->addTab(sculpt_, "Sculpt");
    textures_ = new TexturePanel(doc_, *viewport_);
    left->addTab(textures_, "Textures");
    connect(viewport_, &Viewport::selectionChanged, textures_, &TexturePanel::refresh);
    dock("Shapes and sculpting", "shapes", left, Qt::LeftDockWidgetArea)
        ->setTitleBarWidget(new QWidget);
    tabs_ = tabbed("sideTabs", 290);
    tabs_->addTab(properties_, "Properties");
    tabs_->addTab(advanced_, "Advanced");
    tabs_->addTab(tree_, "Objects");
    tabs_->setTabVisible(tabs_->indexOf(tree_), false); // View menu shows it
    dock("Side panel", "side", tabs_, Qt::RightDockWidgetArea)->setTitleBarWidget(new QWidget);
    connect(advanced_, &AdvancedPanel::sketchRequested, this, &MainWindow::sketch);
    connect(advanced_, &AdvancedPanel::knurlRequested, this, &MainWindow::knurl);

    setAcceptDrops(true);
    createActions();
    auto* view = menuBar()->actions().value(2)->menu();
    view->addSeparator();
    auto* objectsAction = view->addAction("Objects list");
    objectsAction->setObjectName("objectsList");
    objectsAction->setCheckable(true);
    connect(objectsAction, &QAction::toggled, this, [this](bool on) {
        tabs_->setTabVisible(tabs_->indexOf(tree_), on);
        if (on)
            tabs_->setCurrentWidget(tree_);
    });

    unitsBox_ = new QComboBox;
    unitsBox_->addItems({"Millimetres", "Centimetres", "Inches", "Feet"});
    unitsBox_->setObjectName("units");
    snapBox_ = new QComboBox;
    snapBox_->setObjectName("snap");
    for (double step : kSnapSteps)
        snapBox_->addItem(step == 0 ? "Off" : QString("%1 mm").arg(step), step);
    auto* objects = new QCheckBox("Snap to objects");
    objects->setObjectName("snapObjects");
    objects->setToolTip("Dragged objects line up with others. Hold Alt to turn off briefly.");
    objects->setChecked(QSettings().value("snapObjects", true).toBool());
    viewport_->snapObjects = objects->isChecked();
    connect(objects, &QCheckBox::toggled, this, [this](bool on) {
        viewport_->snapObjects = on;
        QSettings().setValue("snapObjects", on);
    });
    statusBar()->addPermanentWidget(aiLabel_);
    statusBar()->addPermanentWidget(objects);
    statusBar()->addPermanentWidget(new QLabel("Snap"));
    statusBar()->addPermanentWidget(snapBox_);
    statusBar()->addPermanentWidget(new QLabel("Units"));
    statusBar()->addPermanentWidget(unitsBox_);
    connect(unitsBox_, &QComboBox::activated, this, [this](int i) {
        doc_.units = Units(i);
        properties_->refresh();
        advanced_->refresh();
        sculpt_->refresh();
    textures_->refresh();
        viewport_->update();
    });
    connect(snapBox_, &QComboBox::activated, this,
            [this](int i) { doc_.snapStep = snapBox_->itemData(i).toDouble(); });

    doc_.onChanged = [this] { documentChanged(); };
    connect(library_, &ShapeLibrary::shapeActivated, viewport_, &Viewport::addShape);
    connect(viewport_, &Viewport::selectionChanged, this, [this] {
        properties_->refresh();
        advanced_->refresh();
        sculpt_->refresh();
        tree_->syncSelection();
        updateActions();
    });
    connect(viewport_, &Viewport::message, this,
            [this](const QString& m) { statusBar()->showMessage(m, 6000); });

    if (!recoveryDir.isEmpty() && QDir().mkpath(recoveryDir)) {
        const QString base = QDir(recoveryDir).filePath(
            QString("recovery-%1").arg(QCoreApplication::applicationPid()));
        recoveryFile_ = base + ".cadproj";
        recoveryLock_ = std::make_unique<QLockFile>(base + ".lock");
        recoveryLock_->setStaleLockTime(0);
        recoveryLock_->tryLock();
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, &MainWindow::autosave);
        timer->start(30000);
    }
    documentChanged();
}

MainWindow::~MainWindow()
{
    doc_.onChanged = nullptr;
}

void MainWindow::restoreAiLink()
{
    if (QSettings().value("ai/allow", false).toBool())
        action("allowAi")->setChecked(true);
}

QAction* MainWindow::action(const QString& name) const { return findChild<QAction*>(name); }

void MainWindow::createActions()
{
    auto make = [this](const char* name, const QString& text, const char* icon,
                       const QKeySequence& key, auto&& slot) {
        auto* a = new QAction(text, this);
        a->setObjectName(name);
        if (icon)
            a->setIcon(toolIcon(icon));
        a->setShortcut(key);
        const QString shortcut = key.toString(QKeySequence::NativeText);
        a->setToolTip(shortcut.isEmpty() ? text : QString("%1 (%2)").arg(text, shortcut));
        connect(a, &QAction::triggered, this, slot);
        addAction(a);
        return a;
    };
    using K = QKeySequence;
    auto* newAction = make("new", "New project", "new", K::New, [this] { newProject(); });
    auto* openAction = make("open", "Open project…", "open", K::Open, [this] { openDialog(); });
    auto* saveAction = make("save", "Save", "save", K::Save, [this] { save(); });
    auto* saveAsAction = make("saveAs", "Save as…", nullptr, K::SaveAs, [this] { saveAs(); });
    auto* importAction = make("import", "Import…", "import", K("Ctrl+I"),
                              [this] { importDialog(); });
    auto* exportAction = make("export", "Export…", "export", K("Ctrl+E"),
                              [this] { exportDialog(false); });
    auto* exportSelected = make("exportSelection", "Export selection…", nullptr, K("Ctrl+Shift+E"),
                                [this] { exportDialog(true); });
    auto* measureAction = make("measure", "Measure", "measure", K("M"), [] {});
    measureAction->setCheckable(true);
    connect(measureAction, &QAction::toggled, viewport_, &Viewport::setMeasuring);
    connect(viewport_, &Viewport::measuringChanged, measureAction, &QAction::setChecked);
    auto* splitAction = make("split", "Split…", "split", K("Ctrl+K"), [this] { splitDialog(); });
    auto* quitAction = make("quit", "Quit", nullptr, K::Quit, [this] { close(); });

    auto* undoAction = make("undo", "Undo", "undo", K::Undo, [this] { doc_.undo(); });
    auto* redoAction = make("redo", "Redo", "redo", K::Redo, [this] { doc_.redo(); });
    auto* copyAction = make("copy", "Copy", "copy", K::Copy, [this] { copy(); });
    auto* pasteAction = make("paste", "Paste", "paste", K::Paste, [this] { paste(); });
    auto* duplicateAction = make("duplicate", "Duplicate", "duplicate", K("Ctrl+D"), [this] {
        const double d = std::max(doc_.snapStep, 1.0) * 5;
        const auto ids = doc_.duplicate(viewport_->selection(), {d, -d, 0});
        viewport_->setSelection({ids.begin(), ids.end()});
    });
    auto* deleteAction = make("delete", "Delete", "delete", K::Delete,
                              [this] { report(doc_.remove(viewport_->selection())); });
    deleteAction->setShortcuts({K(Qt::Key_Delete), K(Qt::Key_Backspace)});
    auto* selectAll = make("selectAll", "Select all", nullptr, K::SelectAll, [this] {
        Document::Ids ids;
        for (const auto& n : doc_.nodes())
            if (n->visible)
                ids.insert(n->id);
        viewport_->setSelection(ids);
    });

    auto* groupAction = make("group", "Group", "group", K("Ctrl+G"),
                             [this] { groupSelection(GroupOp::Combine); });
    auto* keepAction = make("groupKeep", "Group, keep colors", "groupKeep", K("Ctrl+Alt+G"),
                            [this] { groupSelection(GroupOp::Keep); });
    keepAction->setToolTip("Group, keep colors (Ctrl+Alt+G): move parts as one without "
                           "welding them");
    auto* ungroupAction = make("ungroup", "Ungroup", "ungroup", K("Ctrl+Shift+G"),
                               [this] { ungroupSelection(); });
    auto* intersectAction = make("intersect", "Keep only the overlap", nullptr, K(),
                                 [this] { groupSelection(GroupOp::Intersect); });
    auto* floorAction = make("floor", "Drop to floor", nullptr, K("D"), [this] { dropToFloor(); });

    auto* alignMenu = new QMenu("Align", this);
    const char* const alignNames[3][3] = {{"Left", "Centre (left–right)", "Right"},
                                          {"Front", "Centre (front–back)", "Back"},
                                          {"Bottom", "Middle (top–bottom)", "Top"}};
    for (int axis = 0; axis < 3; ++axis) {
        for (int mode = 0; mode < 3; ++mode)
            alignMenu->addAction(alignNames[axis][mode], this, [this, axis, mode] {
                report(doc_.align(viewport_->selection(), axis, AlignMode(mode)));
            });
        alignMenu->addSeparator();
    }
    const char* const spacing[3] = {"Space evenly left–right", "Space evenly front–back",
                                    "Space evenly bottom–top"};
    for (int axis = 0; axis < 3; ++axis)
        alignMenu->addAction(spacing[axis], this, [this, axis] {
            report(doc_.distribute(viewport_->selection(), axis));
        });
    alignMenu->menuAction()->setIcon(toolIcon("align"));
    alignMenu->menuAction()->setObjectName("align");

    auto* mirrorMenu = new QMenu("Mirror", this);
    const char* const mirrorNames[3] = {"Flip left–right", "Flip front–back", "Flip upside down"};
    for (int axis = 0; axis < 3; ++axis)
        mirrorMenu->addAction(mirrorNames[axis], this, [this, axis] {
            report(doc_.mirror(viewport_->selection(), axis));
        });
    mirrorMenu->menuAction()->setIcon(toolIcon("mirror"));
    mirrorMenu->menuAction()->setObjectName("mirror");

    auto* viewMenu = new QMenu("View", this);
    const std::pair<const char*, StandardView> views[] = {
        {"Home", StandardView::Home},   {"Top", StandardView::Top},
        {"Bottom", StandardView::Bottom}, {"Front", StandardView::Front},
        {"Back", StandardView::Back},   {"Left", StandardView::Left},
        {"Right", StandardView::Right}};
    int key = 0;
    for (const auto& [name, view] : views) {
        auto* a = viewMenu->addAction(name, this, [this, v = view] { viewport_->setView(v); });
        a->setShortcut(K(QString::number(key++)));
    }
    viewMenu->addSeparator();
    auto* backgrounds = viewMenu->addMenu("Background colour");
    backgrounds->setObjectName("backgrounds");
    auto useBackground = [this](const QColor& color) {
        viewport_->setBackground(color);
        QSettings().setValue("background", color.name());
    };
    const std::pair<const char*, QColor> presets[] = {
        {"Gunmetal", Viewport::defaultBackground()}, {"Charcoal", {38, 40, 44}},
        {"Black", {12, 13, 15}},                     {"Steel blue", {52, 68, 88}},
        {"Light grey", {198, 202, 208}}};
    for (const auto& [name, color] : presets) {
        QPixmap swatch(16, 16);
        swatch.fill(color);
        backgrounds->addAction(QIcon(swatch), name, this,
                               [useBackground, c = color] { useBackground(c); });
    }
    backgrounds->addAction("Custom…", this, [this, useBackground] {
        const QColor c = QColorDialog::getColor(viewport_->background(), this, "Background colour");
        if (c.isValid())
            useBackground(c);
    });
    viewport_->setBackground(QColor(
        QSettings().value("background", Viewport::defaultBackground().name()).toString()));
    auto* ortho = viewMenu->addAction("Flat (orthographic) view");
    ortho->setObjectName("orthographic");
    ortho->setCheckable(true);
    connect(ortho, &QAction::toggled, viewport_, &Viewport::setOrthographic);
    connect(viewport_, &Viewport::cameraChanged, ortho, [this, ortho] {
        const QSignalBlocker block(ortho);
        ortho->setChecked(viewport_->camera().orthographic);
    });
    auto* fit = viewMenu->addAction("Zoom to fit", this, [this] { viewport_->frame(true); });
    fit->setShortcut(K("F"));
    auto* orbit = viewMenu->addAction("Left-drag on empty space rotates the view");
    orbit->setCheckable(true);
    orbit->setChecked(QSettings().value("leftDragOrbits", false).toBool());
    viewport_->leftDragOrbits = orbit->isChecked();
    connect(orbit, &QAction::toggled, this, [this](bool on) {
        viewport_->leftDragOrbits = on;
        QSettings().setValue("leftDragOrbits", on);
    });

    auto* file = menuBar()->addMenu("&File");
    file->addActions({newAction, openAction});
    recentMenu_ = file->addMenu("Open recent");
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addActions({saveAction, saveAsAction});
    file->addSeparator();
    file->addActions({importAction, exportAction, exportSelected});
    file->addSeparator();
    file->addAction(quitAction);
    auto* edit = menuBar()->addMenu("&Edit");
    edit->addActions({undoAction, redoAction});
    edit->addSeparator();
    edit->addActions({copyAction, pasteAction, duplicateAction, deleteAction, selectAll});
    edit->addSeparator();
    edit->addActions({groupAction, keepAction, ungroupAction, intersectAction, splitAction});
    edit->addMenu(alignMenu);
    edit->addMenu(mirrorMenu);
    edit->addAction(floorAction);
    edit->addSeparator();
    edit->addAction(measureAction);
    menuBar()->addMenu(viewMenu);
    aiLink_ = new AiLink(*this);
    aiLabel_ = new QLabel("AI connection on");
    aiLabel_->setStyleSheet("color: #6cb0ee; padding: 0 8px;");
    aiLabel_->hide();
    auto* ai = menuBar()->addMenu("A&I");
    auto* allow = ai->addAction("Allow AI to connect");
    allow->setObjectName("allowAi");
    allow->setCheckable(true);
    connect(allow, &QAction::toggled, this, [this, allow](bool on) {
        QString problem;
        if (!aiLink_->setListening(on, &problem)) {
            QSignalBlocker quiet(allow);
            allow->setChecked(false);
            viewport_->showMessage(problem);
        }
        aiLabel_->setVisible(aiLink_->listening());
    });
    // Remember what the person chooses (not a start that failed).
    connect(allow, &QAction::triggered, this,
            [allow](bool) { QSettings().setValue("ai/allow", allow->isChecked()); });
    ai->addAction("Connect an AI app…", this, [this] { showAiSetup(this); });
    auto* help = menuBar()->addMenu("&Help");
    help->addAction("About TinkerFab", this, &MainWindow::about);
    help->addAction("Controls", this, [this] {
        QMessageBox::information(
            this, "Controls",
            "Drag shapes from the left into the workspace.\n\n"
            "Rotate view: right-drag\nMove view: middle-drag or Shift+right-drag\n"
            "Zoom: mouse wheel\nSelect several: Shift+click, or drag a box\n\n"
            "Move: drag an object, or use arrow keys (Ctrl+Up/Down for height)\n"
            "Resize: white and black squares (Shift keeps proportions)\n"
            "Exact size: click a size label next to the object, type, press Enter\n"
            "Rotate: drag a curved arrow (15° steps; pull outward or hold Ctrl for 1°),\n"
            "or click the arrow and type the degrees\n\n"
            "Measure: press M or the ruler button, then click two points. Esc finishes.\n"
            "Dragged objects line up with others (hold Alt to stop that).\n\n"
            "Import: File menu, the toolbar, or drop an STL, OBJ, 3MF, STEP or SVG file on the window\n\n"
            "Advanced tab (next to Properties): round edges, hollow out, patterns, "
            "screws and nuts, sketching, clay sculpting\n\n"
            "Split: select, press the Split button or Ctrl+K, choose where to cut\n\n"
            "AI menu: let an AI app such as Claude Desktop build in this window.\n\n"
            "Make a hole: select an object, press Hole, then Group it with a solid.\n\n"
            "Group welds parts into one solid. Group, keep colors (Ctrl+Alt+G) only holds "
            "them together.");
    });

    auto* bar = addToolBar("Main");
    bar->setObjectName("main");
    bar->setMovable(false);
    bar->setIconSize({24, 24});
    bar->addActions({newAction, openAction, saveAction});
    bar->addSeparator();
    bar->addActions({undoAction, redoAction});
    bar->addSeparator();
    bar->addActions({copyAction, pasteAction, duplicateAction, deleteAction});
    bar->addSeparator();
    bar->addActions({groupAction, keepAction, ungroupAction, splitAction});
    bar->addAction(measureAction);
    auto menuButton = [bar](QMenu* menu) {
        bar->addAction(menu->menuAction());
        if (auto* b = qobject_cast<QToolButton*>(bar->widgetForAction(menu->menuAction())))
            b->setPopupMode(QToolButton::InstantPopup);
    };
    menuButton(alignMenu);
    menuButton(mirrorMenu);
    bar->addSeparator();
    bar->addActions({importAction, exportAction});
    auto* viewButton = new QToolButton;
    viewButton->setIcon(toolIcon("view"));
    viewButton->setToolTip("Camera views");
    viewButton->setMenu(viewMenu);
    viewButton->setPopupMode(QToolButton::InstantPopup);
    bar->addWidget(viewButton);
}

void MainWindow::report(const Status& status)
{
    if (!status)
        viewport_->showMessage(QString::fromStdString(status.message));
}

void MainWindow::documentChanged()
{
    viewport_->pruneSelection();
    properties_->refresh();
    if (!doc_.inInteraction())
        advanced_->refresh();
        sculpt_->refresh();
    if (!doc_.inInteraction())
        tree_->refresh();
    {
        const QSignalBlocker a(unitsBox_), b(snapBox_);
        unitsBox_->setCurrentIndex(int(doc_.units));
        for (int i = 0; i < snapBox_->count(); ++i)
            if (snapBox_->itemData(i).toDouble() == doc_.snapStep)
                snapBox_->setCurrentIndex(i);
    }
    const QString name = path_.isEmpty() ? "Untitled" : QFileInfo(path_).completeBaseName();
    setWindowTitle(name + "[*] — TinkerFab");
    setWindowModified(doc_.isModified());
    updateActions();
    viewport_->update();
}

void MainWindow::updateActions()
{
    const auto& selection = viewport_->selection();
    const size_t count = selection.size();
    const bool group = count == 1 && doc_.find(*selection.begin()) &&
                       doc_.find(*selection.begin())->isGroup();
    auto enable = [this](const char* name, bool on) {
        if (auto* a = action(name))
            a->setEnabled(on);
    };
    enable("undo", doc_.canUndo());
    enable("redo", doc_.canRedo());
    for (const char* name : {"copy", "duplicate", "delete", "mirror", "floor", "exportSelection"})
        enable(name, count > 0);
    enable("paste", !clipboard_.empty());
    enable("group", count > 1);
    enable("groupKeep", count > 1);
    enable("split", count > 0);
    enable("intersect", count > 1);
    enable("align", count > 1);
    enable("ungroup", group);
}

bool MainWindow::buildInBackground(std::function<Status()> build, const QString& title,
                                   const QString& text, Status& status)
{
    // `build` owns a share of its data, so giving up on it is safe.
    std::future<Status> work = std::async(std::launch::async, std::move(build));
    auto ready = [&work] {
        return work.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    };

    // Most groups are instant: only show a box for the slow ones.
    QApplication::setOverrideCursor(Qt::WaitCursor);
    work.wait_for(std::chrono::milliseconds(slowGroupDelayMs));
    QApplication::restoreOverrideCursor();
    if (!ready()) {
        QProgressDialog box(text, "Cancel", 0, 0, this);
        box.setObjectName("combining");
        box.setWindowTitle(title);
        box.setWindowModality(Qt::ApplicationModal);
        box.setMinimumDuration(0);
        box.setAutoReset(false);
        box.setAutoClose(false);
        QEventLoop loop;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &loop, [&] {
            if (ready())
                loop.quit();
        });
        connect(&box, &QProgressDialog::canceled, &loop, &QEventLoop::quit);
        poll.start(50);
        box.show();
        loop.exec();
        if (box.wasCanceled()) {
            abandoned_.push_back(std::move(work));
            return false;
        }
    }
    status = work.get();
    return true;
}

void MainWindow::groupSelection(GroupOp op)
{
    std::erase_if(abandoned_, [](std::future<Status>& f) {
        return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    if (grouping_)
        return;
    // Group still works on very detailed parts (sculpted clay, big imports):
    // they are kept together instead of welded.
    const bool fallBack =
        op == GroupOp::Combine && doc_.mustKeepParts(viewport_->selection());
    if (fallBack)
        op = GroupOp::Keep;
    auto pending = std::make_shared<PendingGroup>();
    Status s = doc_.planGroup(viewport_->selection(), op, *pending);
    if (!s)
        return report(s);
    grouping_ = true;
    const bool finished = buildInBackground(
        [pending] { return Document::buildGroup(*pending); }, "Group",
        "Combining shapes…\nDetailed meshes can take a while.", s);
    grouping_ = false;
    if (!finished)
        return viewport_->showMessage("Cancelled. Nothing was changed.");
    NodeId id = 0;
    if (s)
        s = doc_.commitGroup(*pending, &id);
    report(s);
    if (s) {
        viewport_->setSelection({id});
        if (fallBack)
            viewport_->showMessage("Grouped, but not welded: some parts are too detailed. "
                                   "Each part keeps its shape and color.");
    }
}

void MainWindow::knurl(NodeId id, const KnurlSpec& spec)
{
    const NodePtr before = doc_.find(id);
    if (grouping_ || !before)
        return;
    auto result = std::make_shared<Node>();
    auto work = [copy = Document::snapshot({before}).front(), spec, result]() -> Status {
        try {
            *result = knurled(*copy, spec);
            return {};
        } catch (const std::exception& e) {
            return Status::fail(e.what());
        }
    };
    Status s;
    grouping_ = true;
    const bool finished = buildInBackground(std::move(work), "Knurl",
                                            "Cutting the grip…\nThis can take a little while.", s);
    grouping_ = false;
    if (!finished)
        return viewport_->showMessage("Cancelled. Nothing was changed.");
    if (s && doc_.find(id) != before)
        s = Status::fail("The object changed while it was being cut. Try again.");
    if (s)
        s = doc_.edit({id}, [&](Node& n) { n = *result; });
    report(s);
    if (s)
        viewport_->showMessage("Knurl added.");
}

void MainWindow::splitSelection(int axis, double at)
{
    if (grouping_)
        return;
    auto pending = std::make_shared<PendingSplit>();
    Status s = doc_.planSplit(viewport_->selection(), axis, at, *pending);
    if (!s)
        return report(s);
    grouping_ = true;
    const bool finished = buildInBackground(
        [pending] { return Document::buildSplit(*pending); }, "Split",
        "Cutting…\nDetailed meshes can take a while.", s);
    grouping_ = false;
    if (!finished)
        return viewport_->showMessage("Cancelled. Nothing was changed.");
    std::vector<NodeId> upper;
    if (s)
        s = doc_.commitSplit(*pending, &upper);
    report(s);
    if (s) {
        // Select one side only, so it can be dragged away from the other.
        viewport_->setSelection({upper.begin(), upper.end()});
        viewport_->showMessage("Cut in two. Drag the selected piece away to see the faces.");
    }
}

void MainWindow::sketch()
{
    viewport_->stopEdgePicking();
    SketchDialog dialog(doc_.units, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.result())
        return;
    Node n = *dialog.result();
    const Vec3 middle = viewport_->camera().target;
    n.position.x = std::round(middle.x);
    n.position.y = std::round(middle.y);
    viewport_->setSelection({doc_.add(std::move(n))});
}

void MainWindow::splitDialog()
{
    Bounds all;
    for (NodeId id : viewport_->selection())
        if (const auto n = doc_.find(id)) {
            const Bounds b = worldBounds(*n);
            all.add(b.min);
            all.add(b.max);
        }
    if (!all.valid())
        return viewport_->showMessage("Select what you want to cut first.");
    viewport_->setMeasuring(false);

    QDialog dialog(this);
    dialog.setObjectName("split");
    dialog.setWindowTitle("Split");
    auto* form = new QFormLayout(&dialog);
    auto* axis = new QComboBox;
    axis->setObjectName("splitAxis");
    axis->addItems({"Left and right (X)", "Front and back (Y)", "Top and bottom (Z)"});
    auto* distance = new QDoubleSpinBox;
    distance->setObjectName("splitAt");
    distance->setDecimals(3);
    distance->setSuffix(QString(" %1").arg(unitSuffix(doc_.units)));
    auto* from = new QLabel;
    const double unit = millimetersPer(doc_.units);
    auto preview = [&] {
        const int a = axis->currentIndex();
        viewport_->setCutPlane(std::pair{a, all.min[a] + distance->value() * unit});
    };
    auto choose = [&](int a) {
        const char* const sides[] = {"From the left side", "From the front", "From the bottom"};
        from->setText(sides[a]);
        const QSignalBlocker block(distance);
        distance->setRange(0, all.size()[a] / unit);
        distance->setSingleStep(all.size()[a] / unit / 20);
        distance->setValue(all.size()[a] / unit / 2);
        preview();
    };
    form->addRow("Cut into", axis);
    form->addRow(from, distance);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Cut");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(axis, &QComboBox::currentIndexChanged, &dialog, choose);
    connect(distance, &QDoubleSpinBox::valueChanged, &dialog, preview);
    // Start across the longest side: the usual reason is a part too big to print.
    const Vec3 size = all.size();
    const int longest = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
    axis->setCurrentIndex(longest);
    choose(longest);

    // Out of the way, so the preview stays in view.
    dialog.adjustSize();
    dialog.move(viewport_->mapToGlobal(QPoint(16, 16)));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    const int a = axis->currentIndex();
    const double at = all.min[a] + distance->value() * unit;
    viewport_->setCutPlane(std::nullopt);
    if (accepted)
        splitSelection(a, at);
}

void MainWindow::remember(const QString& path)
{
    if (recoveryFile_.isEmpty())
        return; // tests and tools leave the person's list alone
    QStringList recent = QSettings().value("recentFiles").toStringList();
    const QString full = QFileInfo(path).absoluteFilePath();
    recent.removeAll(full);
    recent.prepend(full);
    QSettings().setValue("recentFiles", QStringList(recent.mid(0, 8)));
}

void MainWindow::fillRecentMenu()
{
    recentMenu_->clear();
    for (const QString& path : QSettings().value("recentFiles").toStringList()) {
        if (!QFileInfo::exists(path))
            continue;
        auto* a = recentMenu_->addAction(QFileInfo(path).fileName(), this, [this, path] {
            if (maybeDiscard())
                openFile(path);
        });
        a->setToolTip(path);
    }
    if (recentMenu_->isEmpty())
        recentMenu_->addAction("No recent projects")->setEnabled(false);
}

void MainWindow::about()
{
    QMessageBox box(this);
    box.setWindowTitle("About TinkerFab");
    box.setIconPixmap(QApplication::windowIcon().pixmap(64, 64));
    box.setText(QString("<b>TinkerFab %1</b><br>Simple 3D design for 3D printing.")
                    .arg(TINKERFAB_VERSION));
    box.setInformativeText(
        "Built with Qt (LGPL-3.0), Open CASCADE Technology (LGPL-2.1 with exception), "
        "spdlog, fmt, nlohmann/json and pugixml (MIT), zlib and NanoSVG (zlib licence). "
        "License texts are in the licenses folder next to the program.");
    auto* qt = box.addButton("About Qt", QMessageBox::HelpRole);
    box.addButton(QMessageBox::Close);
    box.exec();
    if (box.clickedButton() == qt)
        QMessageBox::aboutQt(this);
}

void MainWindow::ungroupSelection()
{
    if (viewport_->selection().size() != 1)
        return;
    std::vector<NodeId> ids;
    const Status s = doc_.ungroup(*viewport_->selection().begin(), &ids);
    report(s);
    if (s)
        viewport_->setSelection({ids.begin(), ids.end()});
}

void MainWindow::dropToFloor()
{
    report(doc_.edit(viewport_->selection(),
                     [](Node& n) { n.position.z -= worldBounds(n).min.z; }));
}

void MainWindow::copy()
{
    clipboard_.clear();
    for (const auto& n : doc_.nodes())
        if (viewport_->selection().count(n->id))
            clipboard_.push_back(n);
    pasteCount_ = 0;
    updateActions();
}

void MainWindow::paste()
{
    const double d = std::max(doc_.snapStep, 1.0) * 5 * ++pasteCount_;
    const auto ids = doc_.paste(clipboard_, {d, -d, 0});
    viewport_->setSelection({ids.begin(), ids.end()});
}

bool MainWindow::maybeDiscard()
{
    if (!doc_.isModified())
        return true;
    const auto answer = QMessageBox::question(
        this, "Unsaved changes", "Save the changes to this project first?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::newProject()
{
    if (!maybeDiscard())
        return;
    path_.clear();
    doc_.reset({});
    viewport_->setView(StandardView::Home);
    autosave();
}

void MainWindow::openDialog()
{
    if (!maybeDiscard())
        return;
    const QString path = QFileDialog::getOpenFileName(this, "Open project", {},
                                                      "TinkerFab project (*.cadproj)");
    if (!path.isEmpty())
        openFile(path);
}

bool MainWindow::openFile(const QString& path)
{
    CameraState camera;
    const QString previous = path_;
    path_ = path;
    const Status s = loadProject(toPath(path), doc_, camera);
    if (!s) {
        path_ = previous;
        QMessageBox::warning(this, "Could not open project", QString::fromStdString(s.message));
        return false;
    }
    viewport_->setCamera(camera);
    documentChanged();
    remember(path);
    return true;
}

bool MainWindow::save()
{
    if (path_.isEmpty())
        return saveAs();
    const Status s = saveProject(doc_, viewport_->camera(), toPath(path_));
    if (!s) {
        QMessageBox::warning(this, "Could not save", QString::fromStdString(s.message));
        return false;
    }
    doc_.markSaved();
    documentChanged();
    autosave();
    remember(path_);
    statusBar()->showMessage("Saved", 3000);
    return true;
}

bool MainWindow::saveAs()
{
    QString path = QFileDialog::getSaveFileName(this, "Save project", path_,
                                                "TinkerFab project (*.cadproj)");
    if (path.isEmpty())
        return false;
    if (!path.endsWith(".cadproj", Qt::CaseInsensitive))
        path += ".cadproj";
    const QString previous = path_;
    path_ = path;
    if (save())
        return true;
    path_ = previous;
    return false;
}

void MainWindow::importDialog()
{
    importPaths(QFileDialog::getOpenFileNames(
        this, "Import", {},
        "Models and drawings (*.stl *.obj *.3mf *.step *.stp *.svg);;All files (*)"));
}

void MainWindow::importPaths(const QStringList& paths)
{
    for (const QString& path : paths) {
        double unit = 1.0;
        if (importNeedsUnits(toPath(path))) {
            const QStringList names{"Millimeters (most common)", "Centimeters", "Inches", "Feet"};
            const double sizes[] = {1, 10, 25.4, 304.8};
            bool ok = false;
            const QString choice = QInputDialog::getItem(
                this, "Import units",
                QFileInfo(path).fileName() +
                    " does not say what units it uses.\nIts numbers are in:",
                names, 0, false, &ok);
            if (!ok)
                continue;
            unit = sizes[names.indexOf(choice)];
        }
        importModel(path, unit);
    }
}

bool MainWindow::importModel(const QString& path, double unitMm)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    try {
        ImportResult result = importFile(toPath(path), {unitMm, 3.0});
        const Node original = result.node;
        Node& n = result.node;
        // Arrive in the middle of what is on screen.
        const double step = doc_.snapStep > 0 ? doc_.snapStep : 1;
        n.position.x = std::round(viewport_->camera().target.x / step) * step;
        n.position.y = std::round(viewport_->camera().target.y / step) * step;
        // All the file's objects arrive together, as one undo step.
        Document::Ids added;
        Vec3 size = n.size;
        if (result.others.empty()) {
            added.insert(doc_.add(n));
        } else {
            const Vec3 at{std::round(viewport_->camera().target.x / step) * step,
                          std::round(viewport_->camera().target.y / step) * step, 0};
            Document::Nodes nodes;
            Bounds all;
            result.others.insert(result.others.begin(), original);
            for (const Node& part : result.others) {
                nodes.push_back(std::make_shared<Node>(part));
                const Bounds b = worldBounds(part);
                all.add(b.min);
                all.add(b.max);
            }
            for (NodeId id : doc_.paste(nodes, at))
                added.insert(id);
            size = all.size();
        }
        QApplication::restoreOverrideCursor();
        viewport_->setSelection(added);
        viewport_->frame(true);
        const double per = millimetersPer(doc_.units);
        QString text = QString::fromUtf8("Imported %1: %2 \u00d7 %3 \u00d7 %4 %5")
                           .arg(QFileInfo(path).fileName())
                           .arg(size.x / per, 0, 'g', 4)
                           .arg(size.y / per, 0, 'g', 4)
                           .arg(size.z / per, 0, 'g', 4)
                           .arg(unitSuffix(doc_.units));
        if (!result.note.empty())
            text += ". " + QString::fromStdString(result.note);
        viewport_->showMessage(text);
        return true;
    } catch (const std::exception& e) {
        QApplication::restoreOverrideCursor();
        spdlog::warn("import failed: {}", e.what());
        QMessageBox::warning(this, "Could not import", QString::fromUtf8(e.what()));
        return false;
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e)
{
    for (const QUrl& url : e->mimeData()->urls())
        if (url.isLocalFile())
            e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e)
{
    QStringList paths;
    for (const QUrl& url : e->mimeData()->urls())
        if (url.isLocalFile())
            paths << url.toLocalFile();
    e->acceptProposedAction();
    // Return from the drop before opening dialogs.
    QTimer::singleShot(0, this, [this, paths] {
        for (const QString& path : paths)
            if (path.endsWith(".cadproj", Qt::CaseInsensitive)) {
                if (maybeDiscard())
                    openFile(path);
                return;
            }
        importPaths(paths);
    });
}

Status MainWindow::exportFile(const Document::Nodes& nodes, const QString& path, Format format,
                              bool* cancelled)
{
    if (grouping_)
        return Status::fail("Wait for the current job to finish.");
    // Written beside the destination and moved into place when complete, so a
    // cancelled or failed export leaves no half file and keeps any old one.
    const QFileInfo target(path);
    auto scratch = std::make_shared<QTemporaryDir>(target.absolutePath() + "/.export-XXXXXX");
    if (!scratch->isValid())
        return Status::fail("A file cannot be written in that folder.");
    const auto temporary = toPath(scratch->filePath(target.fileName()));
    auto work = [copies = Document::snapshot(nodes), scratch, temporary, format]() -> Status {
        try {
            switch (format) {
            case Format::ThreeMf: export3mf(copies, temporary); break;
            case Format::Obj: exportObj(copies, temporary); break;
            case Format::Step: exportStep(copies, temporary); break;
            default: exportStl(copies, temporary, format == Format::StlText); break;
            }
            return {};
        } catch (const std::exception& e) {
            return Status::fail(e.what());
        } catch (const Standard_Failure&) {
            return Status::fail("The geometry kernel could not export these shapes.");
        }
    };
    Status status;
    grouping_ = true;
    const bool finished =
        buildInBackground(std::move(work), "Export", "Saving the model…", status);
    grouping_ = false;
    if (cancelled)
        *cancelled = !finished;
    if (!finished || !status)
        return status;
    std::error_code error;
    for (const QString& name : QDir(scratch->path()).entryList(QDir::Files)) { // OBJ has two
        std::filesystem::rename(toPath(scratch->filePath(name)),
                                toPath(target.absolutePath() + "/" + name), error);
        if (error)
            return Status::fail("The file could not be replaced. Is it open in another program?");
    }
    return {};
}

void MainWindow::exportDialog(bool selectionOnly)
{
    Document::Nodes nodes;
    bool holes = false;
    for (const auto& n : doc_.nodes()) {
        if (selectionOnly && !viewport_->selection().count(n->id))
            continue;
        nodes.push_back(n);
        holes |= n->hole && n->visible;
    }
    const QString binary = "STL for 3D printing (*.stl)", ascii = "STL as text (*.stl)",
                  step = "STEP for CAD programs (*.step *.stp)",
                  threeMf = "3MF for 3D printing, with colours (*.3mf)",
                  obj = "OBJ with colours (*.obj)";
    QString filter = binary;
    QString path = QFileDialog::getSaveFileName(this, "Export", {},
                                                binary + ";;" + threeMf + ";;" + obj + ";;" + ascii + ";;" + step,
                                                &filter);
    if (path.isEmpty())
        return;
    const bool isStep = filter == step;
    const bool is3mf = filter == threeMf;
    if (QFileInfo(path).suffix().isEmpty())
        path += isStep ? ".step" : is3mf ? ".3mf" : filter == obj ? ".obj" : ".stl";
    const Format format = isStep ? Format::Step
                          : is3mf ? Format::ThreeMf
                          : filter == obj ? Format::Obj
                          : filter == ascii ? Format::StlText
                                            : Format::Stl;
    bool cancelled = false;
    const Status s = exportFile(nodes, path, format, &cancelled);
    if (cancelled)
        return viewport_->showMessage("Export cancelled. No file was written.");
    if (!s) {
        spdlog::error("export failed: {}", s.message);
        QMessageBox::warning(this, "Could not export", QString::fromStdString(s.message));
        return;
    }
    viewport_->showMessage(holes ? "Exported. Ungrouped holes were left out — group a hole "
                                   "with a solid to cut it."
                                 : "Exported " + QFileInfo(path).fileName());
}

void MainWindow::autosave()
{
    if (recoveryFile_.isEmpty() || doc_.inInteraction())
        return;
    if (!doc_.isModified()) {
        QFile::remove(recoveryFile_);
        return;
    }
    const Status s = saveProject(doc_, viewport_->camera(), toPath(recoveryFile_), false);
    if (!s)
        spdlog::warn("autosave failed: {}", s.message);
}

void MainWindow::offerRecovery()
{
    if (recoveryFile_.isEmpty())
        return;
    const QDir dir = QFileInfo(recoveryFile_).dir();
    for (const QFileInfo& info :
         dir.entryInfoList({"recovery-*.cadproj"}, QDir::Files, QDir::Time)) {
        if (info.absoluteFilePath() == QFileInfo(recoveryFile_).absoluteFilePath())
            continue;
        // A lock we can take belongs to a session that is no longer running.
        QLockFile lock(dir.filePath(info.completeBaseName() + ".lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock())
            continue;
        const auto answer = QMessageBox::question(
            this, "Recover your work?",
            "TinkerFab did not close properly last time. Restore the unsaved project from " +
                info.lastModified().toString("d MMM, hh:mm") + "?",
            QMessageBox::Yes | QMessageBox::Discard, QMessageBox::Yes);
        if (answer == QMessageBox::Yes) {
            if (!openFile(info.absoluteFilePath()))
                return; // keep the file for manual inspection
            path_.clear();
            doc_.markUnsaved();
            documentChanged();
            autosave();
        }
        QFile::remove(info.absoluteFilePath());
        if (answer == QMessageBox::Yes)
            return;
    }
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    if (!maybeDiscard()) {
        e->ignore();
        return;
    }
    if (!recoveryFile_.isEmpty())
        QFile::remove(recoveryFile_);
    e->accept();
}

} // namespace tf
