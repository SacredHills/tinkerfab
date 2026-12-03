#include "core/Document.h"

#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>

namespace tf {

namespace {

constexpr size_t kUndoLimit = 200;
// Every sculpting stroke keeps a whole skin, a few megabytes each.
constexpr size_t kUndoClayLimit = 60;

void trimUndo(std::vector<Document::Nodes>& undo)
{
    if (undo.size() > kUndoLimit)
        undo.erase(undo.begin());
    std::set<const ImportedModel*> skins;
    for (size_t i = undo.size(); i-- > 0;) {
        for (const auto& n : undo[i])
            if (n->clay)
                skins.insert(n->model.get());
        if (skins.size() > kUndoClayLimit) {
            undo.erase(undo.begin(), undo.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            return;
        }
    }
}

// Runs geometry work and turns failures into a Status.
template <class F>
Status guarded(F&& f)
{
    try {
        f();
        return {};
    } catch (const GeometryError& e) {
        return Status::fail(e.what());
    } catch (const Standard_Failure&) {
        return Status::fail("The geometry kernel could not complete that operation.");
    }
}

// True if an edit changed nothing, so it should not become an undo step.
bool unchanged(const Node& a, const Node& b)
{
    return a.name == b.name && a.size == b.size && a.position == b.position &&
           a.rotation == b.rotation && a.scale == b.scale &&
           a.cornerRadius == b.cornerRadius && a.sides == b.sides && a.wall == b.wall &&
           a.color == b.color && a.transparency == b.transparency && a.hole == b.hole &&
           a.visible == b.visible && a.locked == b.locked && a.op == b.op &&
           a.children == b.children && a.model == b.model &&
           a.text == b.text && a.font == b.font && a.bold == b.bold;
}

// A copy sharing no mutable state with the original (geometry caches are filled
// in lazily, so two threads must not share them).
std::shared_ptr<Node> detached(const Node& n)
{
    auto copy = std::make_shared<Node>(n);
    copy->cache.reset();
    for (auto& child : copy->children)
        child = detached(*child);
    return copy;
}

// Painting a group that keeps its parts paints every part.
void repaint(Node& group, const Color* color, const double* transparency)
{
    for (auto& child : group.children) {
        auto copy = std::make_shared<Node>(*child);
        if (color)
            copy->color = *color;
        if (transparency)
            copy->transparency = *transparency;
        repaint(*copy, color, transparency);
        child = copy;
    }
}

// Express parent∘child as a single node transform. Fails if that needs shear.
bool compose(const Node& parent, Node& child)
{
    const Affine p = parent.transform(), c = child.transform();
    const Mat3 m = p.linear * c.linear;
    Vec3 lengths{length(m.column(0)), length(m.column(1)), length(m.column(2))};
    for (int a = 0; a < 3; ++a)
        for (int b = a + 1; b < 3; ++b)
            if (std::abs(dot(m.column(a), m.column(b))) > 1e-6 * lengths[a] * lengths[b])
                return false;

    // Keep the child's mirror signs where possible; fix handedness on X.
    Vec3 scale = lengths;
    for (int i = 0; i < 3; ++i)
        if (child.scale[i] * parent.scale[i] < 0)
            scale[i] = -scale[i];
    if ((scale.x * scale.y * scale.z < 0) != (m.determinant() < 0))
        scale.x = -scale.x;

    Mat3 rotation = m * scaleMatrix({1 / scale.x, 1 / scale.y, 1 / scale.z});
    child.position = p.apply(child.position);
    child.rotation = eulerFromMatrix(rotation);
    if (!child.isGroup()) { // primitives absorb stretch into their real size
        for (int i = 0; i < 3; ++i) {
            child.size[i] *= std::abs(scale[i]);
            scale[i] = scale[i] < 0 ? -1 : 1;
        }
    }
    child.scale = scale;
    return true;
}

} // namespace

double millimetersPer(Units u)
{
    switch (u) {
    case Units::Millimeters: return 1;
    case Units::Centimeters: return 10;
    case Units::Inches: return 25.4;
    case Units::Feet: return 304.8;
    }
    return 1;
}

const char* unitSuffix(Units u)
{
    switch (u) {
    case Units::Millimeters: return "mm";
    case Units::Centimeters: return "cm";
    case Units::Inches: return "in";
    case Units::Feet: return "ft";
    }
    return "mm";
}

NodePtr Document::find(NodeId id) const
{
    for (const auto& n : nodes_)
        if (n->id == id)
            return n;
    return nullptr;
}

Document::Nodes Document::snapshot(const Nodes& nodes)
{
    Nodes out;
    for (const auto& n : nodes)
        out.push_back(detached(*n));
    return out;
}

std::shared_ptr<Node> Document::withFreshIds(const Node& n)
{
    auto copy = std::make_shared<Node>(n);
    copy->id = nextId_++;
    for (auto& child : copy->children)
        child = withFreshIds(*child);
    return copy;
}

void Document::changed()
{
    if (onChanged)
        onChanged();
}

void Document::commit(Nodes next)
{
    if (next == nodes_)
        return;
    if (!interaction_) {
        undo_.push_back(nodes_);
        trimUndo(undo_);
        redo_.clear();
    }
    nodes_ = std::move(next);
    changed();
}

NodeId Document::add(Node node)
{
    validate(node); // check before it enters the document
    auto n = withFreshIds(node);
    Nodes next = nodes_;
    next.push_back(n);
    commit(std::move(next));
    return n->id;
}

std::vector<NodeId> Document::paste(const Nodes& source, const Vec3& offset)
{
    std::vector<NodeId> ids;
    Nodes next = nodes_;
    for (const auto& s : source) {
        auto n = withFreshIds(*s);
        n->position = n->position + offset;
        n->locked = false;
        ids.push_back(n->id);
        next.push_back(n);
    }
    commit(std::move(next));
    return ids;
}

Status Document::edit(const Ids& ids, const std::function<void(Node&)>& change)
{
    Nodes next = nodes_;
    bool locked = false;
    const Status status = guarded([&] {
        for (auto& n : next) {
            if (!ids.count(n->id))
                continue;
            auto copy = std::make_shared<Node>(*n);
            change(*copy);
            if (copy->keepsParts() &&
                !(copy->color == n->color && copy->transparency == n->transparency))
                repaint(*copy, copy->color == n->color ? nullptr : &copy->color,
                        copy->transparency == n->transparency ? nullptr : &copy->transparency);
            if (unchanged(*n, *copy))
                continue;
            // A locked object only accepts unlock / visibility / rename changes.
            if (n->locked && copy->locked &&
                !(copy->position == n->position && copy->rotation == n->rotation &&
                  copy->scale == n->scale && copy->size == n->size)) {
                locked = true;
                continue;
            }
            for (int i = 0; i < 3; ++i)
                if (!std::isfinite(copy->position[i]) || !std::isfinite(copy->rotation[i]) ||
                    !std::isfinite(copy->scale[i]) || std::abs(copy->scale[i]) < 1e-4)
                    throw GeometryError("That value is out of range.");
            validate(*copy);
            n = copy;
        }
    });
    if (!status)
        return status;
    commit(std::move(next));
    return locked ? Status::fail("Locked objects were not changed.") : Status{};
}

Status Document::remove(const Ids& ids)
{
    Nodes next;
    bool locked = false;
    for (const auto& n : nodes_) {
        if (ids.count(n->id) && !n->locked)
            continue;
        locked |= ids.count(n->id) > 0;
        next.push_back(n);
    }
    commit(std::move(next));
    return locked ? Status::fail("Locked objects were not deleted.") : Status{};
}

std::vector<NodeId> Document::duplicate(const Ids& ids, const Vec3& offset)
{
    Nodes source;
    for (const auto& n : nodes_)
        if (ids.count(n->id))
            source.push_back(n);
    return paste(source, offset);
}

Status Document::group(const Ids& ids, GroupOp op, NodeId* result)
{
    PendingGroup pending;
    if (const Status s = planGroup(ids, op, pending); !s)
        return s;
    if (const Status s = buildGroup(pending); !s)
        return s;
    return commitGroup(pending, result);
}

bool Document::mustKeepParts(const Ids& ids) const
{
    bool tooMuch = false, holes = false;
    for (const auto& n : nodes_) {
        if (!ids.count(n->id))
            continue;
        tooMuch |= !canWeld(*n);
        holes |= n->hole;
    }
    return tooMuch && !holes;
}

Status Document::planGroup(const Ids& ids, GroupOp op, PendingGroup& pending) const
{
    Nodes members;
    for (const auto& n : nodes_) {
        if (!ids.count(n->id))
            continue;
        if (n->locked)
            return Status::fail("Unlock the selected objects before grouping them.");
        members.push_back(n);
    }
    if (members.size() < 2)
        return Status::fail("Select at least two objects to group.");

    auto g = std::make_shared<Node>();
    g->kind = ShapeKind::Group;
    g->op = op;
    g->name = op == GroupOp::Intersect ? "Intersection" : "Group";
    for (const auto& m : members)
        g->children.push_back(detached(*m));
    g->hole = std::all_of(members.begin(), members.end(), [](auto& m) { return m->hole; });
    for (const auto& m : members)
        if (!m->hole) {
            g->color = m->color;
            break;
        }

    pending = {std::move(g), std::move(members)};
    return {};
}

Status Document::buildGroup(PendingGroup& pending)
{
    return guarded([&] { centreGroup(*pending.group); });
}

Status Document::commitGroup(const PendingGroup& pending, NodeId* result)
{
    Nodes rest;
    std::size_t found = 0;
    for (const auto& n : nodes_) {
        if (std::find(pending.members.begin(), pending.members.end(), n) != pending.members.end())
            ++found;
        else
            rest.push_back(n);
    }
    if (found != pending.members.size())
        return Status::fail("The objects changed while they were being combined. Try again.");
    auto g = std::make_shared<Node>(*pending.group);
    g->id = nextId_++;
    rest.push_back(g);
    if (result)
        *result = g->id;
    commit(std::move(rest));
    return {};
}

Status Document::split(const Ids& ids, int axis, double at, std::vector<NodeId>* upper)
{
    PendingSplit pending;
    if (const Status s = planSplit(ids, axis, at, pending); !s)
        return s;
    if (const Status s = buildSplit(pending); !s)
        return s;
    return commitSplit(pending, upper);
}

Status Document::planSplit(const Ids& ids, int axis, double at, PendingSplit& pending) const
{
    pending = {axis, at, {}, {}, {}};
    for (const auto& n : nodes_) {
        if (!ids.count(n->id))
            continue;
        if (n->locked)
            return Status::fail("Unlock the selected objects before cutting them.");
        pending.members.push_back(n);
        pending.copies.push_back(detached(*n));
    }
    if (pending.members.empty() || axis < 0 || axis > 2 || !std::isfinite(at))
        return Status::fail("Select something to cut.");
    return {};
}

Status Document::buildSplit(PendingSplit& pending)
{
    return guarded([&] {
        bool any = false;
        for (const auto& copy : pending.copies) {
            std::vector<Node> pieces;
            if (const auto cut = splitNode(*copy, pending.axis, pending.at))
                pieces = {cut->first, cut->second};
            any |= !pieces.empty();
            pending.pieces.push_back(std::move(pieces));
        }
        if (!any)
            throw GeometryError("The cut does not pass through the selected objects.");
    });
}

Status Document::commitSplit(const PendingSplit& pending, std::vector<NodeId>* upper)
{
    Nodes next;
    std::size_t found = 0;
    std::vector<NodeId> ids;
    for (const auto& n : nodes_) {
        const auto it = std::find(pending.members.begin(), pending.members.end(), n);
        if (it == pending.members.end()) {
            next.push_back(n);
            continue;
        }
        ++found;
        const auto& pieces = pending.pieces.at(std::size_t(it - pending.members.begin()));
        if (pieces.empty()) {
            next.push_back(n);
            continue;
        }
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            next.push_back(withFreshIds(pieces[i]));
            if (i == 1)
                ids.push_back(next.back()->id);
        }
    }
    if (found != pending.members.size())
        return Status::fail("The objects changed while they were being cut. Try again.");
    if (upper)
        *upper = ids;
    commit(std::move(next));
    return {};
}

Status Document::replace(const Ids& ids, Node with, NodeId* made)
{
    Nodes next;
    std::size_t found = 0;
    for (const auto& n : nodes_) {
        if (!ids.count(n->id)) {
            next.push_back(n);
            continue;
        }
        if (n->locked)
            return Status::fail("Unlock the selected objects first.");
        ++found;
    }
    if (found == 0 || found != ids.size())
        return Status::fail("Select the objects first.");
    next.push_back(withFreshIds(with));
    if (made)
        *made = next.back()->id;
    commit(std::move(next));
    return {};
}

Status Document::ungroup(NodeId id, std::vector<NodeId>* released)
{
    const NodePtr g = find(id);
    if (!g || !g->isGroup())
        return Status::fail("Select a group to ungroup.");
    if (g->locked)
        return Status::fail("Unlock the group before ungrouping it.");

    Nodes next;
    std::vector<NodeId> ids;
    for (const auto& n : nodes_) {
        if (n->id != id) {
            next.push_back(n);
            continue;
        }
        for (const auto& child : g->children) {
            auto c = std::make_shared<Node>(*child);
            if (!compose(*g, *c))
                return Status::fail("This group was stretched in a way that would distort its "
                                    "rotated parts. Undo the stretch, then ungroup.");
            const Status status = guarded([&] { validate(*c); });
            if (!status)
                return status;
            ids.push_back(c->id);
            next.push_back(c);
        }
    }
    if (released)
        *released = ids;
    commit(std::move(next));
    return {};
}

Status Document::align(const Ids& ids, int axis, AlignMode mode)
{
    std::vector<std::pair<NodeId, Bounds>> items;
    Bounds all;
    const Status status = guarded([&] {
        for (const auto& n : nodes_)
            if (ids.count(n->id)) {
                items.emplace_back(n->id, worldBounds(*n));
                all.add(items.back().second);
            }
    });
    if (!status)
        return status;
    if (items.size() < 2)
        return Status::fail("Select at least two objects to align.");

    auto pick = [&](const Bounds& b) {
        return mode == AlignMode::Min   ? b.min[axis]
               : mode == AlignMode::Max ? b.max[axis]
                                        : b.center()[axis];
    };
    Nodes next = nodes_;
    for (auto& n : next)
        for (const auto& [id, bounds] : items)
            if (n->id == id && !n->locked) {
                const double delta = pick(all) - pick(bounds);
                if (std::abs(delta) > 1e-9) {
                    auto copy = std::make_shared<Node>(*n);
                    copy->position[axis] += delta;
                    n = copy;
                }
            }
    commit(std::move(next));
    return {};
}

Status Document::distribute(const Ids& ids, int axis)
{
    std::vector<std::pair<NodeId, Bounds>> items;
    const Status status = guarded([&] {
        for (const auto& n : nodes_)
            if (ids.count(n->id))
                items.emplace_back(n->id, worldBounds(*n));
    });
    if (!status)
        return status;
    if (items.size() < 3)
        return Status::fail("Select at least three objects to space them evenly.");

    std::stable_sort(items.begin(), items.end(), [&](const auto& a, const auto& b) {
        return a.second.center()[axis] < b.second.center()[axis];
    });
    double occupied = 0;
    for (const auto& [id, b] : items)
        occupied += b.size()[axis];
    const double gap = (items.back().second.max[axis] - items.front().second.min[axis] - occupied) /
                       double(items.size() - 1);

    Nodes next = nodes_;
    double cursor = items.front().second.max[axis] + gap;
    for (size_t i = 1; i + 1 < items.size(); ++i) {
        const double delta = cursor - items[i].second.min[axis];
        cursor += items[i].second.size()[axis] + gap;
        for (auto& n : next)
            if (n->id == items[i].first && !n->locked && std::abs(delta) > 1e-9) {
                auto copy = std::make_shared<Node>(*n);
                copy->position[axis] += delta;
                n = copy;
            }
    }
    commit(std::move(next));
    return {};
}

Status Document::mirror(const Ids& ids, int axis)
{
    Bounds all;
    const Status status = guarded([&] {
        for (const auto& n : nodes_)
            if (ids.count(n->id) && !n->locked)
                all.add(worldBounds(*n));
    });
    if (!status)
        return status;
    if (!all.valid())
        return Status::fail("Select an unlocked object to mirror.");

    // With M a reflection: M R S = (M R M)(M S), where M R M negates the two
    // Euler angles about the other axes.
    return edit(ids, [&](Node& n) {
        if (n.locked)
            return;
        n.position[axis] = 2 * all.center()[axis] - n.position[axis];
        for (int i = 0; i < 3; ++i)
            if (i != axis && n.rotation[i] != 0)
                n.rotation[i] = -n.rotation[i];
        n.scale[axis] = -n.scale[axis];
    });
}

Status Document::reorder(NodeId id, int delta)
{
    Nodes next = nodes_;
    for (size_t i = 0; i < next.size(); ++i) {
        if (next[i]->id != id)
            continue;
        const auto j = std::clamp<long long>((long long)i + delta, 0, (long long)next.size() - 1);
        const NodePtr moved = next[i];
        next.erase(next.begin() + (long long)i);
        next.insert(next.begin() + j, moved);
        commit(std::move(next));
        return {};
    }
    return Status::fail("That object no longer exists.");
}

void Document::beginInteraction()
{
    if (!interaction_)
        interaction_ = nodes_;
}

void Document::endInteraction()
{
    if (!interaction_)
        return;
    Nodes before = std::move(*interaction_);
    interaction_.reset();
    if (before != nodes_) {
        undo_.push_back(std::move(before));
        trimUndo(undo_);
        redo_.clear();
        changed();
    }
}

void Document::cancelInteraction()
{
    if (!interaction_)
        return;
    nodes_ = std::move(*interaction_);
    interaction_.reset();
    changed();
}

void Document::undo()
{
    cancelInteraction();
    if (undo_.empty())
        return;
    redo_.push_back(std::move(nodes_));
    nodes_ = std::move(undo_.back());
    undo_.pop_back();
    changed();
}

void Document::redo()
{
    cancelInteraction();
    if (redo_.empty())
        return;
    undo_.push_back(std::move(nodes_));
    nodes_ = std::move(redo_.back());
    redo_.pop_back();
    changed();
}

void Document::reset(Nodes nodes)
{
    interaction_.reset();
    undo_.clear();
    redo_.clear();
    nextId_ = 1;
    nodes_.clear();
    for (const auto& n : nodes)
        nodes_.push_back(withFreshIds(*n));
    saved_ = nodes_;
    changed();
}

} // namespace tf
