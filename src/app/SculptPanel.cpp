#include "app/SculptPanel.h"

#include "app/LengthBox.h"
#include "app/PanelWidgets.h"
#include "app/Viewport.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGuiApplication>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

namespace tf {

SculptPanel::SculptPanel(Document& doc, Viewport& viewport, QWidget* parent)
    : QWidget(parent), doc_(doc), viewport_(viewport)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* page = new QWidget;
    scroll->setWidget(page);
    outer->addWidget(scroll);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note("1. Overlap some shapes to rough out your model.\n"
                           "2. Select them all and blend.\n"
                           "3. Sculpt."));
    auto* form = new QFormLayout;
    softness_ = length("claySoftness", 3);
    softness_->setToolTip("How far the shapes flow into each other. 0 keeps joins sharp.");
    detail_ = combo("clayDetail", {"Low", "Medium", "High", "Very high"});
    detail_->setCurrentIndex(1);
    form->addRow("Softness", softness_);
    form->addRow("Detail", detail_);
    layout->addLayout(form);
    makeClay_ = button("makeClay", "Blend into clay");
    layout->addWidget(makeClay_);

    sculptButton_ = button("sculpt", "Sculpt");
    sculptButton_->setCheckable(true);
    layout->addWidget(sculptButton_);
    auto* grid = new QGridLayout;
    brushes_ = new QButtonGroup(this);
    const char* const names[] = {"Pull", "Push", "Puff",  "Smooth",
                                 "Flatten", "Grab", "Crease", "Pinch"};
    const char* const tips[] = {"Raise the surface (Ctrl pushes)",
                                "Dent the surface (Ctrl pulls)",
                                "Swell every part outwards",
                                "Even out bumps (or hold Shift with any brush)",
                                "Press an area flat",
                                "Drag a part somewhere else: arms, ears, noses",
                                "Cut a sharp line: mouths, fingers, folds (Ctrl raises one)",
                                "Gather the surface together to sharpen an edge"};
    for (int i = 0; i < 8; ++i) {
        auto* b = button(qPrintable(QString("brush%1").arg(names[i])), names[i]);
        b->setCheckable(true);
        b->setChecked(i == 0);
        b->setToolTip(tips[i]);
        brushes_->addButton(b, i);
        grid->addWidget(b, i / 3, i % 3);
    }
    layout->addLayout(grid);
    auto* settings = new QFormLayout;
    brushSize_ = length("brushSize", 5);
    brushSize_->setToolTip("The radius of the white ring.");
    strength_ = new QSlider(Qt::Horizontal);
    strength_->setObjectName("brushStrength");
    strength_->setRange(5, 100);
    strength_->setValue(50);
    mirror_ = new QCheckBox("Mirror left and right");
    mirror_->setObjectName("sculptMirror");
    mirror_->setChecked(true);
    addDetail_ = new QCheckBox("Add detail as I brush");
    addDetail_->setObjectName("sculptAddDetail");
    addDetail_->setChecked(true);
    addDetail_->setToolTip("A small brush makes the skin finer where it touches.");
    settings->addRow("Size", brushSize_);
    settings->addRow("Strength", strength_);
    settings->addRow(mirror_);
    settings->addRow(addDetail_);
    layout->addLayout(settings);
    evenOut_ = button("evenOut", "Even out the skin");
    evenOut_->setToolTip("Rebuilds the triangles evenly at the Detail chosen above. Very fine "
                         "creases soften.");
    layout->addWidget(evenOut_);
    layout->addWidget(note("Drag on the clay to sculpt. Drag beside it to turn the view. "
                           "For fine detail, zoom in and make the brush smaller. "
                           "Esc to finish."));
    layout->addStretch();

    connect(makeClay_, &QPushButton::clicked, this,
            [this] { blendIntoClay(viewport_.selection(), softness_->mm()); });
    connect(evenOut_, &QPushButton::clicked, this, [this] {
        if (const auto n = single(); n && n->clay)
            blendIntoClay({n->id}, 0);
    });
    connect(sculptButton_, &QPushButton::clicked, this, [this](bool on) {
        const auto n = single();
        if (on && n) {
            const Vec3 s = n->size;
            brushSize_->setMm(std::max({s.x, s.y, s.z}) / 10);
            sendBrush();
            report(attempt([&] { viewport_.startSculpt(n->id); }), "Drag on the clay to sculpt.");
        } else {
            viewport_.stopSculpt();
        }
        refresh();
    });
    connect(brushes_, &QButtonGroup::idClicked, this, [this] { sendBrush(); });
    connect(brushSize_, &QDoubleSpinBox::valueChanged, this, [this] { sendBrush(); });
    connect(strength_, &QSlider::valueChanged, this, [this] { sendBrush(); });
    connect(mirror_, &QCheckBox::toggled, this, [this] { sendBrush(); });
    connect(addDetail_, &QCheckBox::toggled, this, [this] { sendBrush(); });
    
    connect(&viewport_, &Viewport::sculptChanged, this, &SculptPanel::refresh);
    refresh();
}

void SculptPanel::hideEvent(QHideEvent* e)
{
    viewport_.stopSculpt();
    QWidget::hideEvent(e);
}

LengthBox* SculptPanel::length(const char* name, double mm)
{
    auto* box = new LengthBox(name, mm);
    lengths_.push_back(box);
    return box;
}

NodePtr SculptPanel::single() const
{
    const auto& selection = viewport_.selection();
    return selection.size() == 1 ? doc_.find(*selection.begin()) : nullptr;
}

void SculptPanel::refresh()
{
    for (LengthBox* box : lengths_)
        box->setUnits(doc_.units);
    const auto one = single();
    const bool sculpting = viewport_.sculpting();
    makeClay_->setEnabled(!viewport_.selection().empty());
    sculptButton_->setEnabled(one && one->clay);
    sculptButton_->setChecked(sculpting);
    sculptButton_->setText(sculpting ? "Done sculpting" : "Sculpt");
    evenOut_->setEnabled(one && one->clay);
}

void SculptPanel::report(const Status& status, const QString& done)
{
    if (!status)
        viewport_.showMessage(QString::fromStdString(status.message));
    else if (!done.isEmpty())
        viewport_.showMessage(done);
}

void SculptPanel::sendBrush()
{
    Viewport::SculptSettings s;
    s.brush = Brush(brushes_->checkedId());
    s.radius = std::max(0.1, brushSize_->mm());
    s.strength = strength_->value() / 100.0;
    s.mirror = mirror_->isChecked();
    s.addDetail = addDetail_->isChecked();
    viewport_.setSculptSettings(s);
}

void SculptPanel::blendIntoClay(const Document::Ids& ids, double softness)
{
    const bool wasSculpting = viewport_.sculpting();
    viewport_.stopSculpt();
    std::vector<NodePtr> chosen;
    for (const auto& n : doc_.nodes())
        if (ids.count(n->id))
            chosen.push_back(n);
    if (chosen.empty())
        return;
    const int cells[] = {40, 64, 96, 150};
    NodeId made = 0;
    Status s;
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const Status built = attempt([&] {
        Node clay = makeClayNode(blendClay(chosen, softness, cells[detail_->currentIndex()]));
        for (const auto& n : chosen)
            if (!n->hole) { // keep the first solid's colour and name
                if (chosen.size() == 1 || n->clay) {
                    clay.color = n->color;
                    if (n->clay)
                        clay.name = n->name;
                }
                break;
            }
        s = doc_.replace(ids, std::move(clay), &made);
    });
    QGuiApplication::restoreOverrideCursor();
    if (!built)
        s = built;
    if (s)
        viewport_.setSelection({made});
    report(s, "Made into clay. Press Sculpt to shape it.");
    if (s && wasSculpting)
        report(attempt([&] { viewport_.startSculpt(made); }));
    refresh();
}

} // namespace tf
