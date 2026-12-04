#include "app/AdvancedPanel.h"

#include "app/LengthBox.h"
#include "app/PanelWidgets.h"
#include "app/Viewport.h"
#include "core/Shaping.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolBox>
#include <QVBoxLayout>

#include <cmath>

namespace tf {

namespace {

QSpinBox* counter(const char* name, int value, int low)
{
    auto* s = new QSpinBox;
    s->setObjectName(name);
    s->setRange(low, 200);
    s->setValue(value);
    return s;
}

} // namespace

AdvancedPanel::AdvancedPanel(Document& doc, Viewport& viewport, QWidget* parent)
    : QWidget(parent), doc_(doc), viewport_(viewport)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    pages_ = new QToolBox;
    pages_->setObjectName("advancedPages");
    auto add = [this](QWidget* page, const QString& title) {
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(page);
        pages_->addItem(scroll, title);
    };
    add(edgesPage(), "Round or bevel edges");
    add(hollowPage(), "Hollow out");
    add(patternPage(), "Pattern");
    add(threadPage(), "Screws and nuts");
    add(sketchPage(), "Sketch");
    add(knurlPage(), "Knurl (grip)");
    outer->addWidget(pages_);

    connect(pages_, &QToolBox::currentChanged, this, [this](int page) {
        if (page != 0)
            viewport_.stopEdgePicking();
    });
    connect(&viewport_, &Viewport::edgesChanged, this, &AdvancedPanel::refresh);
    choosePreset();
    refresh();
}

void AdvancedPanel::hideEvent(QHideEvent* e)
{
    viewport_.stopEdgePicking();
    QWidget::hideEvent(e);
}

LengthBox* AdvancedPanel::length(const char* name, double mm)
{
    auto* box = new LengthBox(name, mm);
    lengths_.push_back(box);
    return box;
}

QWidget* AdvancedPanel::edgesPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("Select one object, press Pick edges, then click edges in the 3D view."));
    pick_ = button("pickEdges", "Pick edges");
    pick_->setCheckable(true);
    layout->addWidget(pick_);
    allEdges_ = button("allEdges", "Pick all edges");
    layout->addWidget(allEdges_);
    edgeCount_ = note("");
    layout->addWidget(edgeCount_);
    auto* form = new QFormLayout;
    edgeStyle_ = combo("edgeStyle", {"Rounded", "Bevelled"});
    edgeSize_ = length("edgeSize", 2);
    form->addRow("Style", edgeStyle_);
    form->addRow("Size", edgeSize_);
    layout->addLayout(form);
    applyEdges_ = button("applyEdges", "Apply");
    layout->addWidget(applyEdges_);
    layout->addStretch();

    auto start = [this] {
        const auto n = single();
        if (!n)
            return false;
        const Status s = attempt([&] { viewport_.startEdgePicking(n->id); });
        report(s, "Click edges to pick them. Esc to finish.");
        return s.ok;
    };
    connect(pick_, &QPushButton::clicked, this, [this, start](bool on) {
        if (on)
            start();
        else
            viewport_.stopEdgePicking();
        refresh();
    });
    connect(allEdges_, &QPushButton::clicked, this, [this, start] {
        if (viewport_.pickingEdges() || start())
            viewport_.pickAllEdges();
    });
    connect(applyEdges_, &QPushButton::clicked, this, &AdvancedPanel::applyEdges);
    return page;
}

QWidget* AdvancedPanel::hollowPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("Turn a solid into a box, cup or case with walls of one thickness."));
    auto* form = new QFormLayout;
    wall_ = length("hollowWall", 2);
    openSide_ = combo("openSide", {"Closed", "Top", "Bottom", "Front", "Back", "Left", "Right"});
    openSide_->setCurrentIndex(1);
    form->addRow("Wall", wall_);
    form->addRow("Open side", openSide_);
    layout->addLayout(form);
    hollow_ = button("hollow", "Hollow out");
    layout->addWidget(hollow_);
    layout->addStretch();
    connect(hollow_, &QPushButton::clicked, this, &AdvancedPanel::applyHollow);
    return page;
}

QWidget* AdvancedPanel::patternPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("Repeat the selected objects."));
    patternType_ = combo("patternType", {"Row or grid", "Circle"});
    layout->addWidget(patternType_);

    gridRows_ = new QWidget;
    auto* grid = new QFormLayout(gridRows_);
    grid->setContentsMargins(0, 0, 0, 0);
    countX_ = counter("countX", 3, 1);
    countY_ = counter("countY", 1, 1);
    stepX_ = length("stepX", 30);
    stepY_ = length("stepY", 30);
    grid->addRow("Across (X)", countX_);
    grid->addRow("Spacing X", stepX_);
    grid->addRow("Deep (Y)", countY_);
    grid->addRow("Spacing Y", stepY_);
    layout->addWidget(gridRows_);

    circleRows_ = new QWidget;
    auto* circle = new QFormLayout(circleRows_);
    circle->setContentsMargins(0, 0, 0, 0);
    count_ = counter("patternCount", 6, 2);
    radius_ = length("patternRadius", 30);
    angle_ = new QDoubleSpinBox;
    angle_->setObjectName("patternAngle");
    angle_->setRange(-360, 360);
    angle_->setValue(360);
    angle_->setSuffix("°");
    turn_ = new QCheckBox("Turn the copies");
    turn_->setChecked(true);
    circle->addRow("How many", count_);
    circle->addRow("Radius", radius_);
    circle->addRow("Angle", angle_);
    circle->addRow(turn_);
    circle->addRow(note("The circle's centre is one radius to the left of the selection."));
    layout->addWidget(circleRows_);
    circleRows_->hide();

    repeat_ = button("repeat", "Make pattern");
    layout->addWidget(repeat_);
    layout->addStretch();
    connect(patternType_, &QComboBox::currentIndexChanged, this, [this](int i) {
        gridRows_->setVisible(i == 0);
        circleRows_->setVisible(i == 1);
    });
    connect(repeat_, &QPushButton::clicked, this, &AdvancedPanel::applyPattern);
    return page;
}

QWidget* AdvancedPanel::threadPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto* form = new QFormLayout;
    threadType_ = combo("threadType", {"Screw", "Nut", "Threaded hole"});
    preset_ = combo("threadPreset", {});
    for (const ThreadPreset& p : threadPresets())
        preset_->addItem(p.name);
    preset_->addItem("Custom");
    preset_->setCurrentText("M6");
    head_ = combo("threadHead", {"No head (rod)", "Hex", "Socket cap", "Countersunk"});
    head_->setCurrentIndex(1);
    diameter_ = length("threadDiameter", 6);
    pitch_ = length("threadPitch", 1);
    threadLength_ = length("threadLength", 20);
    headWidth_ = length("headWidth", 10);
    headHeight_ = length("headHeight", 4);
    gap_ = length("threadGap", 0.2);
    perInch_ = new QLabel;
    leftHand_ = new QCheckBox("Left-hand thread");
    leftHand_->setObjectName("leftHand");
    headLabel_ = new QLabel("Head");
    widthLabel_ = new QLabel("Head width");
    heightLabel_ = new QLabel("Head height");
    lengthLabel_ = new QLabel("Length");
    form->addRow("Make", threadType_);
    form->addRow("Size", preset_);
    form->addRow("Diameter", diameter_);
    form->addRow("Pitch", pitch_);
    form->addRow("", perInch_);
    form->addRow(lengthLabel_, threadLength_);
    form->addRow(headLabel_, head_);
    form->addRow(widthLabel_, headWidth_);
    form->addRow(heightLabel_, headHeight_);
    form->addRow("Fit gap", gap_);
    form->addRow(leftHand_);
    layout->addLayout(form);
    gap_->setToolTip("Extra room so printed parts screw together. Used by nuts and holes.");
    addThread_ = button("addThread", "Add to scene");
    updateThread_ = button("updateThread", "Update selected");
    layout->addWidget(addThread_);
    layout->addWidget(updateThread_);
    layout->addWidget(note("For a threaded hole: move it into your part, select both, then Group. "
                           "Test-print a short one first to check the fit gap."));
    layout->addStretch();

    connect(preset_, &QComboBox::activated, this, [this] { choosePreset(); });
    connect(threadType_, &QComboBox::activated, this, [this] { choosePreset(); });
    connect(head_, &QComboBox::activated, this, [this] { choosePreset(); });
    // Typing a size of one's own is no longer the standard one.
    for (LengthBox* box : {diameter_, pitch_})
        connect(box, &QDoubleSpinBox::valueChanged, this, [this] {
            preset_->setCurrentIndex(preset_->count() - 1);
            refresh();
        });
    connect(addThread_, &QPushButton::clicked, this, &AdvancedPanel::addThread);
    connect(updateThread_, &QPushButton::clicked, this, &AdvancedPanel::updateThread);
    return page;
}

QWidget* AdvancedPanel::sketchPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("Draw your own flat outline, then pull it up into a solid or spin it "
                           "into a vase or knob."));
    auto* open = button("newSketch", "New sketch…");
    layout->addWidget(open);
    layout->addStretch();
    connect(open, &QPushButton::clicked, this, &AdvancedPanel::sketchRequested);
    return page;
}

QWidget* AdvancedPanel::knurlPage()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("Cut a grip into the side of a round object standing upright, such as "
                           "a knob or handle. Select it, then press Add knurl."));
    auto* form = new QFormLayout;
    knurlStyle_ = combo("knurlStyle", {"Diamond", "Straight"});
    knurlCount_ = counter("knurlCount", 40, 8);
    knurlDepth_ = length("knurlDepth", 0.35);
    knurlTop_ = length("knurlTop", 0);
    knurlBottom_ = length("knurlBottom", 0);
    form->addRow("Style", knurlStyle_);
    form->addRow("Grooves around", knurlCount_);
    form->addRow("Depth", knurlDepth_);
    form->addRow("Smooth top", knurlTop_);
    form->addRow("Smooth bottom", knurlBottom_);
    layout->addLayout(form);
    knurl_ = button("addKnurl", "Add knurl");
    layout->addWidget(knurl_);
    layout->addWidget(note("To change it afterwards, press Undo and add it again."));
    layout->addStretch();
    connect(knurl_, &QPushButton::clicked, this, [this] {
        const auto n = single();
        if (!n)
            return;
        KnurlSpec spec;
        spec.diamond = knurlStyle_->currentIndex() == 0;
        spec.count = knurlCount_->value();
        spec.depth = knurlDepth_->mm();
        spec.smoothTop = knurlTop_->mm();
        spec.smoothBottom = knurlBottom_->mm();
        emit knurlRequested(n->id, spec);
    });
    return page;
}

void AdvancedPanel::showThreadRows()
{
    const auto type = ThreadSpec::Type(threadType_->currentIndex());
    const auto head = ThreadSpec::Head(head_->currentIndex());
    const bool screw = type == ThreadSpec::Type::Screw, nut = type == ThreadSpec::Type::Nut;
    const bool headed = screw && head != ThreadSpec::Head::None;
    headLabel_->setVisible(screw);
    head_->setVisible(screw);
    widthLabel_->setText(nut || head == ThreadSpec::Head::Hex ? "Across flats" : "Head width");
    widthLabel_->setVisible(headed || nut);
    headWidth_->setVisible(headed || nut);
    const bool height = headed && head != ThreadSpec::Head::Countersunk;
    heightLabel_->setVisible(height);
    headHeight_->setVisible(height);
    lengthLabel_->setText(nut ? "Thickness" : "Length");
    gap_->setEnabled(!screw);
}

void AdvancedPanel::choosePreset()
{
    const int i = preset_->currentIndex();
    const auto& presets = threadPresets();
    double flats = diameter_->mm() * 1.7;
    if (i >= 0 && i < int(presets.size())) {
        diameter_->setMm(presets[i].diameter);
        pitch_->setMm(presets[i].pitch);
        flats = presets[i].flats;
    }
    ThreadSpec s = threadSpec();
    standardHead(s, flats);
    headWidth_->setMm(s.headWidth);
    headHeight_->setMm(s.headHeight);
    if (s.type == ThreadSpec::Type::Nut)
        threadLength_->setMm(s.length);
    refresh();
}

ThreadSpec AdvancedPanel::threadSpec() const
{
    ThreadSpec s;
    s.type = ThreadSpec::Type(threadType_->currentIndex());
    s.head = ThreadSpec::Head(head_->currentIndex());
    s.diameter = diameter_->mm();
    s.pitch = pitch_->mm();
    s.length = threadLength_->mm();
    s.headWidth = headWidth_->mm();
    s.headHeight = headHeight_->mm();
    s.gap = gap_->mm();
    s.leftHand = leftHand_->isChecked();
    return s;
}

void AdvancedPanel::showSpec(const ThreadSpec& s)
{
    threadType_->setCurrentIndex(int(s.type));
    head_->setCurrentIndex(int(s.head));
    diameter_->setMm(s.diameter);
    pitch_->setMm(s.pitch);
    threadLength_->setMm(s.length);
    headWidth_->setMm(s.headWidth);
    headHeight_->setMm(s.headHeight);
    gap_->setMm(s.gap);
    leftHand_->setChecked(s.leftHand);
    preset_->setCurrentIndex(preset_->count() - 1);
    for (std::size_t i = 0; i < threadPresets().size(); ++i)
        if (std::abs(threadPresets()[i].diameter - s.diameter) < 1e-3 &&
            std::abs(threadPresets()[i].pitch - s.pitch) < 1e-3)
            preset_->setCurrentIndex(int(i));
}

NodePtr AdvancedPanel::single() const
{
    const auto& selection = viewport_.selection();
    return selection.size() == 1 ? doc_.find(*selection.begin()) : nullptr;
}

void AdvancedPanel::refresh()
{
    for (LengthBox* box : lengths_)
        box->setUnits(doc_.units);
    const auto one = single();
    // Show the settings of a screw or nut when it is picked.
    if (one && one->thread) {
        if (one->id != shownThread_ || one->thread != shownSpec_) {
            shownThread_ = one->id;
            shownSpec_ = one->thread;
            showSpec(*one->thread);
        }
    } else {
        shownThread_ = 0;
        shownSpec_.reset();
    }
    showThreadRows();
    const bool inches = doc_.units == Units::Inches || doc_.units == Units::Feet;
    perInch_->setVisible(inches);
    if (pitch_->mm() > 0)
        perInch_->setText(QString("%1 threads per inch").arg(25.4 / pitch_->mm(), 0, 'f', 1));

    const bool picking = viewport_.pickingEdges();
    const std::size_t picked = viewport_.pickedEdges().size();
    pick_->setChecked(picking);
    pick_->setEnabled(one != nullptr);
    allEdges_->setEnabled(one != nullptr);
    applyEdges_->setEnabled(picking && picked > 0);
    edgeCount_->setText(picking ? QString("%1 picked").arg(picked) : QString());
    edgeCount_->setVisible(picking);
    hollow_->setEnabled(one != nullptr);
    knurl_->setEnabled(one != nullptr);
    repeat_->setEnabled(!viewport_.selection().empty());
    updateThread_->setVisible(one && one->thread);
}

void AdvancedPanel::report(const Status& status, const QString& done)
{
    if (!status)
        viewport_.showMessage(QString::fromStdString(status.message));
    else if (!done.isEmpty())
        viewport_.showMessage(done);
}

void AdvancedPanel::applyEdges()
{
    const NodeId id = viewport_.edgeNode();
    const std::vector<int> edges = viewport_.pickedEdges();
    if (!id || edges.empty())
        return;
    const double size = edgeSize_->mm();
    const bool bevel = edgeStyle_->currentIndex() == 1;
    const Status s =
        doc_.edit({id}, [&](Node& n) { n = finishEdges(n, edges, size, bevel); });
    report(s, bevel ? "Edges bevelled." : "Edges rounded.");
    refresh();
}

void AdvancedPanel::applyHollow()
{
    const auto one = single();
    if (!one)
        return;
    const double wall = wall_->mm();
    const auto side = OpenSide(openSide_->currentIndex());
    report(doc_.edit({one->id}, [&](Node& n) { n = hollowed(n, wall, side); }), "Hollowed out.");
}

void AdvancedPanel::applyPattern()
{
    PatternSpec spec;
    spec.circle = patternType_->currentIndex() == 1;
    spec.countX = countX_->value();
    spec.countY = countY_->value();
    spec.stepX = stepX_->mm();
    spec.stepY = stepY_->mm();
    spec.count = count_->value();
    spec.radius = radius_->mm();
    spec.angle = angle_->value();
    spec.turn = turn_->isChecked();
    std::vector<NodePtr> chosen;
    for (const auto& n : doc_.nodes())
        if (viewport_.selection().count(n->id))
            chosen.push_back(n);
    Document::Ids selected = viewport_.selection();
    std::size_t made = 0;
    const Status s = attempt([&] {
        Document::Nodes copies;
        for (Node& copy : patternCopies(chosen, spec))
            copies.push_back(std::make_shared<Node>(std::move(copy)));
        made = copies.size();
        for (NodeId id : doc_.paste(copies, {}))
            selected.insert(id);
    });
    if (s)
        viewport_.setSelection(selected);
    report(s, QString("Made %1 copies.").arg(made));
}

void AdvancedPanel::addThread()
{
    const ThreadSpec spec = threadSpec();
    NodeId id = 0;
    const Status s = attempt([&] {
        Node n = makeThreadNode(spec);
        const Vec3 middle = viewport_.camera().target;
        n.position.x = std::round(middle.x);
        n.position.y = std::round(middle.y);
        id = doc_.add(std::move(n));
    });
    if (s)
        viewport_.setSelection({id});
    report(s);
}

void AdvancedPanel::updateThread()
{
    const auto one = single();
    if (!one || !one->thread)
        return;
    const ThreadSpec spec = threadSpec();
    const Status s = doc_.edit({one->id}, [&](Node& n) {
        setThread(n, spec);
        n.hole = spec.type == ThreadSpec::Type::Hole;
    });
    report(s, "Updated.");
}

} // namespace tf
