#include "app/TexturePanel.h"
#include "app/LengthBox.h"
#include "app/Viewport.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

namespace tf {

TexturePanel::TexturePanel(Document& doc, Viewport& viewport, QWidget* parent)
    : QWidget(parent), doc_(doc), viewport_(viewport)
{
    auto* layout = new QVBoxLayout(this);
    auto note = [&](const QString& text) {
        auto* label = new QLabel(text);
        label->setWordWrap(true);
        layout->addWidget(label);
    };
    note("Select a part, pick a pattern and press Add. It goes on the part's top. Then select "
         "both and Group.");
    types_ = new QListWidget;
    types_->setObjectName("textureType");
    types_->addItems({"Grip: ridges", "Grip: diamond knurl", "Grip: raised dots", "Vent: slots",
                      "Vent: round holes", "Vent: honeycomb"});
    types_->setFixedHeight(types_->sizeHintForRow(0) * 6 + 2 * types_->frameWidth() + 4);
    layout->addWidget(types_);

    fit_ = new QCheckBox("Fit to the selected part");
    fit_->setObjectName("textureFit");
    fit_->setChecked(true);
    layout->addWidget(fit_);

    auto* form = new QFormLayout;
    auto box = [&](const char* name, const char* title) {
        auto* b = new LengthBox(name, 1);
        form->addRow(title, b);
        return b;
    };
    width_ = box("textureWidth", "Width");
    depth_ = box("textureDepth", "Depth");
    spacing_ = box("textureSpacing", "Spacing");
    size_ = box("textureSize", "Piece size");
    height_ = box("textureHeight", "Thickness");
    width_->setMm(40);
    depth_->setMm(30);
    layout->addLayout(form);

    auto* addButton = new QPushButton("Add");
    addButton->setObjectName("addTexture");
    layout->addWidget(addButton);
    note("Grips cut half their thickness into the face. Vents cut down from the top by their "
         "thickness, less 1 mm that stands above.");
    layout->addStretch();

    connect(types_, &QListWidget::currentRowChanged, this, &TexturePanel::choose);
    connect(fit_, &QCheckBox::toggled, this, &TexturePanel::refresh);
    connect(addButton, &QPushButton::clicked, this, &TexturePanel::add);
    types_->setCurrentRow(0);
}

void TexturePanel::choose(int row)
{
    const TextureSpec s = textureDefaults(TextureType(row));
    spacing_->setMm(s.spacing);
    size_->setMm(s.size);
    size_->setEnabled(s.type != TextureType::Diamond);
    height_->setMm(s.height);
}

void TexturePanel::refresh()
{
    for (LengthBox* box : {width_, depth_, spacing_, size_, height_})
        box->setUnits(doc_.units);
    const bool fitting = fit_->isChecked() && !viewport_.selection().empty();
    width_->setEnabled(!fitting);
    depth_->setEnabled(!fitting);
}

TextureSpec TexturePanel::spec() const
{
    TextureSpec s;
    s.type = TextureType(types_->currentRow());
    s.width = width_->mm();
    s.depth = depth_->mm();
    s.spacing = spacing_->mm();
    s.size = size_->mm();
    s.height = height_->mm();
    return s;
}

void TexturePanel::add()
{
    Bounds part;
    for (NodeId id : viewport_.selection())
        if (const auto n = doc_.find(id)) {
            const Bounds b = worldBounds(*n);
            part.add(b.min);
            part.add(b.max);
        }
    TextureSpec s = spec();
    const bool vent = s.type >= TextureType::Slots;
    if (part.valid() && fit_->isChecked()) {
        // Grips run just past the edges; vents leave a rim to hold them together.
        const double grow = vent ? -std::max(4.0, 0.2 * std::min(part.size().x, part.size().y))
                                 : s.type == TextureType::Dots ? -1.0 : 1.0;
        s.width = part.size().x + grow;
        s.depth = part.size().y + grow;
    }
    try {
        Node n = makeTextureNode(s);
        if (part.valid()) {
            n.position.x = part.center().x;
            n.position.y = part.center().y;
            // Sunk into the top face: half for grips, all but 1 mm for vents.
            const double sunk = vent ? std::max(n.size.z - 1, n.size.z / 2) : n.size.z / 2;
            n.position.z = part.max.z - sunk + n.size.z / 2;
        } else {
            const Vec3 middle = viewport_.camera().target;
            n.position.x = std::round(middle.x);
            n.position.y = std::round(middle.y);
        }
        const bool hole = n.hole;
        viewport_.setSelection({doc_.add(std::move(n))});
        viewport_.showMessage(hole ? "Added as a hole. Ctrl+click your part too, then Group."
                                   : "Added. Ctrl+click your part too, then Group.");
    } catch (const GeometryError& e) {
        viewport_.showMessage(e.what());
    }
}

} // namespace tf
