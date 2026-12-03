#include "app/ObjectTree.h"

#include "app/Viewport.h"

#include <QContextMenuEvent>
#include <QHeaderView>
#include <QMenu>
#include <QTimer>

#include <functional>

namespace tf {

namespace {
constexpr int kId = Qt::UserRole;
}

ObjectTree::ObjectTree(Document& doc, Viewport& view, QWidget* parent)
    : QTreeWidget(parent), doc_(doc), viewport_(view)
{
    setColumnCount(3);
    setHeaderLabels({"Object", "Show", "Lock"});
    header()->setStretchLastSection(false);
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setContextMenuPolicy(Qt::CustomContextMenu);

    connect(this, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (refreshing_)
            return;
        Document::Ids ids;
        for (auto* item : selectedItems())
            if (const auto id = item->data(0, kId).toULongLong())
                ids.insert(id);
        refreshing_ = true;
        viewport_.setSelection(ids);
        refreshing_ = false;
    });
    connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        const NodeId id = item->data(0, kId).toULongLong();
        if (refreshing_ || !id)
            return;
        const std::string name = item->text(0).trimmed().toStdString();
        const bool visible = item->checkState(1) == Qt::Checked;
        const bool locked = item->checkState(2) == Qt::Checked;
        // Deferred: editing rebuilds the tree, which would delete `item`.
        QTimer::singleShot(0, this, [this, id, column, name, visible, locked] {
            doc_.edit({id}, [&](Node& n) {
                if (column == 0 && !name.empty())
                    n.name = name;
                if (column == 1)
                    n.visible = visible;
                if (column == 2)
                    n.locked = locked;
            });
            viewport_.pruneSelection();
            refresh();
        });
    });
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        auto* item = itemAt(at);
        const NodeId id = item ? item->data(0, kId).toULongLong() : 0;
        if (!id)
            return;
        QMenu menu(this);
        menu.addAction("Rename", this, [this, item] { editItem(item, 0); });
        menu.addAction("Move up", this, [this, id] { doc_.reorder(id, -1); });
        menu.addAction("Move down", this, [this, id] { doc_.reorder(id, 1); });
        menu.exec(viewport()->mapToGlobal(at));
    });
}

void ObjectTree::refresh()
{
    refreshing_ = true;
    clear();
    std::function<void(QTreeWidgetItem*, const Node&)> addChildren =
        [&](QTreeWidgetItem* parent, const Node& node) {
            for (const auto& child : node.children) {
                auto* item = new QTreeWidgetItem(parent);
                item->setText(0, QString::fromStdString(child->name) +
                                     (child->hole ? " (hole)" : ""));
                item->setFlags(Qt::ItemIsEnabled); // part of its group
                addChildren(item, *child);
            }
        };
    for (const auto& n : doc_.nodes()) {
        auto* item = new QTreeWidgetItem(this);
        item->setText(0, QString::fromStdString(n->name));
        item->setData(0, kId, qulonglong(n->id));
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
                       Qt::ItemIsUserCheckable);
        item->setCheckState(1, n->visible ? Qt::Checked : Qt::Unchecked);
        item->setCheckState(2, n->locked ? Qt::Checked : Qt::Unchecked);
        addChildren(item, *n);
    }
    refreshing_ = false;
    syncSelection();
}

void ObjectTree::syncSelection()
{
    if (refreshing_)
        return;
    refreshing_ = true;
    for (int i = 0; i < topLevelItemCount(); ++i) {
        auto* item = topLevelItem(i);
        item->setSelected(viewport_.selection().count(item->data(0, kId).toULongLong()) > 0);
    }
    refreshing_ = false;
}

} // namespace tf
