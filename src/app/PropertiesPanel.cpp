#include "app/PropertiesPanel.h"

#include "app/Viewport.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QApplication>
#include <QFontComboBox>
#include "app/TextShape.h"
#include "core/Shaping.h"

namespace tf {

namespace {
QDoubleSpinBox* spinBox(const char* objectName)
{
    auto* s = new QDoubleSpinBox;
    s->setObjectName(objectName);
    s->setDecimals(3);
    s->setRange(-1e6, 1e6);
    // Apply on Enter, focus-out or arrow clicks, not on every typed digit.
    s->setKeyboardTracking(false);
    return s;
}
} // namespace

PropertiesPanel::PropertiesPanel(Document& doc, Viewport& viewport, QWidget* parent)
    : QWidget(parent), doc_(doc), viewport_(viewport)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    hint_ = new QLabel("Select an object to change its size, position and colour.");
    hint_->setWordWrap(true);
    hint_->setMargin(12);
    outer->addWidget(hint_);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    body_ = new QWidget;
    scroll->setWidget(body_);
    outer->addWidget(scroll, 1);
    outer->addStretch();
    auto* layout = new QVBoxLayout(body_);

    auto* mode = new QHBoxLayout;
    solid_ = new QPushButton("Solid");
    hole_ = new QPushButton("Hole");
    auto* group = new QButtonGroup(this);
    for (QPushButton* b : {solid_, hole_}) {
        b->setCheckable(true);
        b->setMinimumHeight(32);
        group->addButton(b);
        mode->addWidget(b);
    }
    solid_->setToolTip("A normal object");
    hole_->setToolTip("Cuts material away when grouped with solid objects");
    layout->addLayout(mode);
    connect(solid_, &QPushButton::clicked, this, [this] { edit([](Node& n) { n.hole = false; }); });
    connect(hole_, &QPushButton::clicked, this, [this] { edit([](Node& n) { n.hole = true; }); });

    auto* swatches = new QGridLayout;
    swatches->setSpacing(4);
    const char* const colors[] = {"#de4538", "#ee8c29", "#f2c01f", "#4da64d", "#26a68c",
                                  "#298cd9", "#3d73b8", "#8c52b8", "#d9598c", "#9aa3af"};
    int i = 0;
    for (const char* hex : colors) {
        auto* b = new QPushButton;
        b->setFixedSize(28, 24);
        b->setStyleSheet(QString("background:%1;border:1px solid rgba(0,0,0,50);border-radius:4px").arg(hex));
        b->setToolTip(hex);
        connect(b, &QPushButton::clicked, this, [this, hex] { chooseColor(QColor(hex)); });
        swatches->addWidget(b, i / 5, i % 5);
        ++i;
    }
    layout->addLayout(swatches);
    auto* custom = new QPushButton("Custom colour…");
    connect(custom, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(Qt::white, this, "Object colour");
        if (c.isValid())
            chooseColor(c);
    });
    layout->addWidget(custom);

    auto* transparencyRow = new QFormLayout;
    transparency_ = new QSlider(Qt::Horizontal);
    transparency_->setRange(0, 90);
    transparencyRow->addRow("Transparency", transparency_);
    layout->addLayout(transparencyRow);
    connect(transparency_, &QSlider::sliderPressed, this, [this] { doc_.beginInteraction(); });
    connect(transparency_, &QSlider::sliderReleased, this, [this] { doc_.endInteraction(); });
    connect(transparency_, &QSlider::valueChanged, this, [this](int v) {
        edit([v](Node& n) { n.transparency = v / 100.0; });
    });

    smooth_ = new QPushButton("Smooth outline");
    smooth_->setObjectName("smoothOutline");
    smooth_->setToolTip("Turn the gentle corners of a pulled-up sketch into curves. "
                        "Sharp points stay sharp.");
    layout->addWidget(smooth_);
    connect(smooth_, &QPushButton::clicked, this,
            [this] { edit([](Node& n) { n = smoothed(n); }); });

    single_ = new QWidget;
    auto* single = new QVBoxLayout(single_);
    single->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(single_);

    name_ = new QLineEdit;
    name_->setObjectName("name");
    auto* nameRow = new QFormLayout;
    nameRow->addRow("Name", name_);
    single->addLayout(nameRow);
    connect(name_, &QLineEdit::editingFinished, this, [this] {
        const std::string text = name_->text().trimmed().toStdString();
        if (!text.empty())
            edit([&](Node& n) { n.name = text; });
    });

    textBox_ = new QGroupBox("Text");
    auto* textForm = new QFormLayout(textBox_);
    text_ = new QLineEdit;
    text_->setObjectName("text");
    text_->setMaxLength(kMaxTextLength);
    font_ = new QFontComboBox;
    font_->setObjectName("font");
    font_->setEditable(false);
    font_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    font_->setMinimumContentsLength(10);
    bold_ = new QCheckBox("Bold");
    bold_->setObjectName("bold");
    letterSize_ = spinBox("letterSize");
    textForm->addRow("Words", text_);
    textForm->addRow("Letter size", letterSize_);
    connect(letterSize_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const double mm = v * millimetersPer(doc_.units);
        edit([=](Node& n) {
            if (!n.text.empty())
                setLetterSize(n, mm);
        });
    });
    textForm->addRow("Font", font_);
    textForm->addRow(bold_);
    single->addWidget(textBox_);
    connect(text_, &QLineEdit::editingFinished, this, &PropertiesPanel::applyText);
    connect(font_, &QFontComboBox::currentFontChanged, this, &PropertiesPanel::applyText);
    connect(bold_, &QCheckBox::toggled, this, &PropertiesPanel::applyText);

    auto section = [&](const char* title, const std::array<const char*, 3>& labels,
                       const std::array<const char*, 3>& names, QDoubleSpinBox** boxes) {
        auto* box = new QGroupBox(title);
        auto* form = new QFormLayout(box);
        for (int k = 0; k < 3; ++k) {
            boxes[k] = spinBox(names[size_t(k)]);
            form->addRow(labels[size_t(k)], boxes[k]);
        }
        single->addWidget(box);
        return form;
    };
    auto* sizeForm = section("Size", {"Width (X)", "Depth (Y)", "Height (Z)"},
                             {"width", "depth", "height"}, size_);
    lockProportions_ = new QCheckBox("Lock proportions");
    lockProportions_->setObjectName("lockProportions");
    sizeForm->addRow(lockProportions_);
    connect(lockProportions_, &QCheckBox::toggled, this,
            [this](bool on) { viewport_.lockProportions = on; });
    section("Position", {"X", "Y", "Z (bottom)"}, {"x", "y", "z"}, position_);
    section("Rotation", {"Around X", "Around Y", "Around Z"}, {"rx", "ry", "rz"}, rotation_);

    extras_ = new QFormLayout;
    radius_ = spinBox("radius");
    wall_ = spinBox("wall");
    sides_ = new QSpinBox;
    sides_->setObjectName("sides");
    sides_->setRange(3, 64);
    sides_->setKeyboardTracking(false);
    extras_->addRow("Corner radius", radius_);
    extras_->addRow("Wall thickness", wall_);
    extras_->addRow("Sides", sides_);
    single->addLayout(extras_);
    locked_ = new QCheckBox("Locked");
    single->addWidget(locked_);
    layout->addStretch();

    for (int k = 0; k < 3; ++k) {
        connect(size_[k], &QDoubleSpinBox::valueChanged, this, [this, k](double v) {
            const double mm = v * millimetersPer(doc_.units);
            const bool uniform = lockProportions_->isChecked();
            edit([=](Node& n) { resizeOnFloor(n, k, mm, uniform); });
        });
        connect(position_[k], &QDoubleSpinBox::valueChanged, this, [this, k](double v) {
            const double mm = v * millimetersPer(doc_.units);
            edit([=](Node& n) {
                if (k == 2)
                    n.position.z += mm - worldBounds(n).min.z;
                else
                    n.position[k] = mm;
            });
        });
        connect(rotation_[k], &QDoubleSpinBox::valueChanged, this,
                [this, k](double v) { edit([=](Node& n) { n.rotation[k] = v; }); });
    }
    connect(radius_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const double mm = v * millimetersPer(doc_.units);
        edit([=](Node& n) { n.cornerRadius = mm; });
    });
    connect(wall_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const double mm = v * millimetersPer(doc_.units);
        edit([=](Node& n) { n.wall = mm; });
    });
    connect(sides_, &QSpinBox::valueChanged, this,
            [this](int v) { edit([=](Node& n) { n.sides = v; }); });
    connect(locked_, &QCheckBox::toggled, this,
            [this](bool on) { edit([=](Node& n) { n.locked = on; }); });

    setMinimumWidth(230);
    refresh();
}

void PropertiesPanel::edit(const std::function<void(Node&)>& change)
{
    if (refreshing_ || viewport_.selection().empty())
        return;
    const Status s = doc_.edit(viewport_.selection(), change);
    if (!s) {
        viewport_.showMessage(QString::fromStdString(s.message));
        refresh(); // show the last valid values again
    }
}

void PropertiesPanel::applyText()
{
    if (refreshing_ || viewport_.selection().size() != 1)
        return;
    const NodePtr n = doc_.find(*viewport_.selection().begin());
    if (!n || n->text.empty())
        return;
    const QString words = text_->text();
    const QString family = font_->currentFont().family();
    const bool bold = bold_->isChecked();
    if (words.trimmed().toStdString() == n->text && family.toStdString() == n->font &&
        bold == n->bold)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    edit([&](Node& node) { setText(node, words, family, bold); });
    QApplication::restoreOverrideCursor();
}

void PropertiesPanel::chooseColor(const QColor& c)
{
    edit([&](Node& n) {
        n.color = {float(c.redF()), float(c.greenF()), float(c.blueF())};
        n.hole = false;
    });
}

void PropertiesPanel::refresh()
{
    refreshing_ = true;
    const auto& selection = viewport_.selection();
    hint_->setVisible(selection.empty());
    body_->parentWidget()->parentWidget()->setVisible(!selection.empty());

    const NodePtr n = selection.empty() ? nullptr : doc_.find(*selection.begin());
    if (n) {
        solid_->setChecked(!n->hole);
        hole_->setChecked(n->hole);
        {
            const QSignalBlocker block(transparency_);
            transparency_->setValue(int(std::lround(n->transparency * 100)));
        }
        single_->setVisible(selection.size() == 1);
        smooth_->setVisible(std::all_of(selection.begin(), selection.end(), [this](NodeId id) {
            const NodePtr one = doc_.find(id);
            return one && canSmooth(*one);
        }));
    }
    if (n && selection.size() == 1) {
        const double unit = millimetersPer(doc_.units);
        const QString suffix = QString(" %1").arg(unitSuffix(doc_.units));
        const Vec3 dim = dimensions(*n);
        const double bottom = worldBounds(*n).min.z;
        for (int k = 0; k < 3; ++k) {
            size_[k]->setSuffix(suffix);
            size_[k]->setRange(0.001, 1e5);
            size_[k]->setValue(dim[k] / unit);
            position_[k]->setSuffix(suffix);
            position_[k]->setValue((k == 2 ? bottom : n->position[k]) / unit);
            rotation_[k]->setSuffix("°");
            rotation_[k]->setValue(n->rotation[k]);
            size_[k]->setEnabled(!n->locked);
            position_[k]->setEnabled(!n->locked);
            rotation_[k]->setEnabled(!n->locked);
        }
        if (!name_->hasFocus() || name_->text().isEmpty())
            name_->setText(QString::fromStdString(n->name));
        for (QDoubleSpinBox* box : {radius_, wall_})
            box->setSuffix(suffix);
        radius_->setRange(0, 1e5);
        radius_->setValue(n->cornerRadius / unit);
        wall_->setRange(0.001, 1e5);
        wall_->setValue(n->wall / unit);
        sides_->setValue(n->sides);
        extras_->setRowVisible(radius_, n->kind == ShapeKind::Box);
        extras_->setRowVisible(wall_, n->kind == ShapeKind::Tube);
        extras_->setRowVisible(sides_, n->kind == ShapeKind::Polygon ||
                                           n->kind == ShapeKind::Pyramid);
        locked_->setChecked(n->locked);
        textBox_->setVisible(!n->text.empty());
        if (!n->text.empty()) {
            const QSignalBlocker blockText(text_), blockFont(font_), blockBold(bold_);
            text_->setText(QString::fromStdString(n->text));
            letterSize_->setSuffix(QString(" %1").arg(unitSuffix(doc_.units)));
            letterSize_->setRange(0.001, 1e5);
            letterSize_->setValue(letterSize(*n) / millimetersPer(doc_.units));
            font_->setCurrentFont(QFont(QString::fromStdString(n->font)));
            bold_->setChecked(n->bold);
            textBox_->setEnabled(!n->locked);
        }
    }
    refreshing_ = false;
}

} // namespace tf
