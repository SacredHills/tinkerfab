#include "app/ShapeLibrary.h"

#include "app/Icons.h"
#include "app/TextShape.h"
#include "app/Viewport.h"

#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QVBoxLayout>

namespace tf {

namespace {
class ShapeList : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QStringList mimeTypes() const override { return {kShapeMimeType}; }
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override
    {
        if (items.isEmpty())
            return nullptr;
        auto* data = new QMimeData;
        data->setData(kShapeMimeType, items.first()->data(Qt::UserRole).toString().toUtf8());
        return data;
    }
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
};
} // namespace

ShapeLibrary::ShapeLibrary(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search shapes");
    search_->setClearButtonEnabled(true);
    layout->addWidget(search_);
    layout->addWidget(new QLabel("<b>Basic shapes</b>"));

    list_ = new ShapeList;
    list_->setViewMode(QListView::IconMode);
    list_->setIconSize({52, 52});
    list_->setGridSize({84, 94});
    list_->setWordWrap(true);
    list_->setMovement(QListView::Static);
    list_->setResizeMode(QListView::Adjust);
    list_->setDragEnabled(true);
    list_->setDragDropMode(QAbstractItemView::DragOnly);
    layout->addWidget(list_);

    for (const char* id : {"cube", "box", "text", "sphere", "cylinder", "cone", "torus", "wedge",
                           "pyramid", "roof", "tube", "roundedbox", "polygon"}) {
        const bool isText = QString(id) == "text";
        Node node = isText ? makeTextNode("A", "Arial", true) : libraryShape(id);
        if (isText)
            node.size.z = 10; // a chunkier letter reads better as an icon
        const QString name = QString::fromStdString(node.name);
        auto* item = new QListWidgetItem(QIcon(shapeThumbnail(node, 120)), name, list_);
        item->setData(Qt::UserRole, QString(id));
        item->setToolTip(name + " — drag into the workspace, or double-click");
    }

    connect(search_, &QLineEdit::textChanged, this, &ShapeLibrary::setFilter);
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        emit shapeActivated(item->data(Qt::UserRole).toString());
    });
    setMinimumWidth(215);
}

void ShapeLibrary::setFilter(const QString& text)
{
    if (search_->text() != text)
        search_->setText(text);
    for (int i = 0; i < list_->count(); ++i)
        list_->item(i)->setHidden(!list_->item(i)->text().contains(text, Qt::CaseInsensitive));
}

} // namespace tf
