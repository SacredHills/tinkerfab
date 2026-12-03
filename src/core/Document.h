#pragma once
#include "core/Geometry.h"

#include <functional>
#include <set>

namespace tf {

struct Status {
    bool ok = true;
    std::string message; // beginner-readable, set when !ok
    explicit operator bool() const { return ok; }
    static Status fail(std::string m) { return {false, std::move(m)}; }
};

enum class Units { Millimeters, Centimeters, Inches, Feet };
double millimetersPer(Units u);
const char* unitSuffix(Units u);

enum class AlignMode { Min, Center, Max };

// The scene plus its undo history. Every mutating call is transactional: it
// either succeeds completely or leaves the document untouched.
// A group on its way: the slow geometry can be built on another thread because
// `group` is a private copy of the members.
struct PendingGroup {
    std::shared_ptr<Node> group;
    std::vector<NodePtr> members;
};

// A cut on its way, built the same way as a group.
struct PendingSplit {
    int axis = 0;
    double at = 0;
    std::vector<NodePtr> members;                  // the originals
    std::vector<std::shared_ptr<Node>> copies;     // private, for building
    std::vector<std::vector<Node>> pieces;         // per member; empty if not cut
};

class Document {
public:
    using Nodes = std::vector<NodePtr>;
    using Ids = std::set<NodeId>;

    const Nodes& nodes() const { return nodes_; }
    NodePtr find(NodeId id) const;
    // Private copies of `nodes`, safe to hand to another thread.
    static Nodes snapshot(const Nodes& nodes);

    Units units = Units::Millimeters;
    double snapStep = 1.0; // mm, 0 = off

    NodeId add(Node node);
    std::vector<NodeId> paste(const Nodes& source, const Vec3& offset);
    Status edit(const Ids& ids, const std::function<void(Node&)>& change);
    Status remove(const Ids& ids);
    std::vector<NodeId> duplicate(const Ids& ids, const Vec3& offset);
    Status group(const Ids& ids, GroupOp op, NodeId* result = nullptr);
    // True if welding these cannot work but keeping them as parts can: a mesh
    // is too detailed (or has gaps) and there is no hole that needs cutting.
    bool mustKeepParts(const Ids& ids) const;
    // group() in three steps. Only build() may run off the main thread.
    Status planGroup(const Ids& ids, GroupOp op, PendingGroup& pending) const;
    static Status buildGroup(PendingGroup& pending);
    Status commitGroup(const PendingGroup& pending, NodeId* result = nullptr);
    // Cut objects with the plane `axis` = `at`. Objects it misses stay as they are.
    Status split(const Ids& ids, int axis, double at, std::vector<NodeId>* upper = nullptr);
    Status planSplit(const Ids& ids, int axis, double at, PendingSplit& pending) const;
    static Status buildSplit(PendingSplit& pending);
    Status commitSplit(const PendingSplit& pending, std::vector<NodeId>* upper = nullptr);
    // Swap these objects for one new object, in a single undo step.
    Status replace(const Ids& ids, Node with, NodeId* made = nullptr);
    Status ungroup(NodeId id, std::vector<NodeId>* released = nullptr);
    Status align(const Ids& ids, int axis, AlignMode mode);
    Status distribute(const Ids& ids, int axis);
    Status mirror(const Ids& ids, int axis); // about the selection's centre
    Status reorder(NodeId id, int delta);

    // Group several edit() calls (a mouse drag) into one undo step.
    void beginInteraction();
    void endInteraction();
    void cancelInteraction();
    bool inInteraction() const { return interaction_.has_value(); }

    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void undo();
    void redo();

    bool isModified() const { return nodes_ != saved_; }
    void markSaved() { saved_ = nodes_; }
    void markUnsaved() { saved_ = {nullptr}; }

    // Replace the whole scene (project load). Clears history.
    void reset(Nodes nodes);

    // Called after any change to the scene.
    std::function<void()> onChanged;

private:
    void commit(Nodes next);
    void changed();
    std::shared_ptr<Node> withFreshIds(const Node& n);

    Nodes nodes_, saved_;
    std::vector<Nodes> undo_, redo_;
    std::optional<Nodes> interaction_;
    NodeId nextId_ = 1;
};

} // namespace tf
