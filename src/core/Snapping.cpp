#include "core/Snapping.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace tf {

std::vector<SnapPoint> outlinePoints(const Mesh& mesh)
{
    // Merge coincident segment ends.
    std::map<std::array<long long, 3>, int> ids;
    std::vector<Vec3> points;
    std::vector<std::array<int, 2>> segments;
    std::vector<std::vector<int>> at; // segments meeting at each point
    auto id = [&](size_t i) {
        const Vec3 p{mesh.edges[i], mesh.edges[i + 1], mesh.edges[i + 2]};
        const auto [it, added] = ids.emplace(
            std::array<long long, 3>{std::llround(p.x * 1e3), std::llround(p.y * 1e3),
                                     std::llround(p.z * 1e3)},
            int(points.size()));
        if (added) {
            points.push_back(p);
            at.emplace_back();
        }
        return it->second;
    };
    for (size_t i = 0; i + 5 < mesh.edges.size(); i += 6) {
        const int a = id(i), b = id(i + 3);
        if (a == b)
            continue;
        at[a].push_back(int(segments.size()));
        at[b].push_back(int(segments.size()));
        segments.push_back({a, b});
    }

    auto other = [&](int s, int p) { return segments[s][0] == p ? segments[s][1] : segments[s][0]; };
    // The segment that carries on smoothly from `s` through point `p`, or -1.
    auto onward = [&](int s, int p) {
        const Vec3 in = normalized(points[p] - points[other(s, p)]);
        int found = -1;
        for (int t : at[p])
            if (t != s && dot(in, normalized(points[other(t, p)] - points[p])) > 0.9) {
                if (found >= 0)
                    return -1; // ambiguous
                found = t;
            }
        return found;
    };

    struct Chain {
        std::vector<int> points;
        bool loop = false;
    };
    std::vector<Chain> chains;
    std::vector<char> used(segments.size(), 0), onLoop(points.size(), 0);
    for (int first = 0; first < int(segments.size()); ++first) {
        if (used[first])
            continue;
        used[first] = 1;
        Chain chain;
        chain.points = {segments[first][0], segments[first][1]};
        for (int end = 0; end < 2 && !chain.loop; ++end) {
            int s = first, p = chain.points.back();
            for (int t = onward(s, p); t >= 0 && !used[t]; t = onward(s, p)) {
                used[t] = 1;
                s = t;
                p = other(s, p);
                chain.points.push_back(p);
                if (p == chain.points.front()) {
                    chain.loop = true;
                    break;
                }
            }
            if (!chain.loop)
                std::reverse(chain.points.begin(), chain.points.end());
        }
        if (chain.loop)
            for (int p : chain.points)
                onLoop[p] = 1;
        chains.push_back(std::move(chain));
    }

    std::vector<SnapPoint> out;
    std::vector<char> corner(points.size(), 0);
    for (const Chain& c : chains) {
        if (c.loop) { // length-weighted centre: exact for circles and ellipses
            Vec3 sum;
            double total = 0;
            for (size_t i = 1; i < c.points.size(); ++i) {
                const Vec3 a = points[c.points[i - 1]], b = points[c.points[i]];
                sum = sum + (a + b) * (length(b - a) / 2);
                total += length(b - a);
            }
            if (total > 0)
                out.push_back({sum * (1 / total), SnapKind::Centre});
            continue;
        }
        const int a = c.points.front(), b = c.points.back();
        if (onLoop[a] && onLoop[b])
            continue; // the seam of a cylinder is not a real edge to a person
        for (int p : {a, b})
            if (!onLoop[p] && !corner[p]) {
                corner[p] = 1;
                out.push_back({points[p], SnapKind::Corner});
            }
        const Vec3 along = normalized(points[b] - points[a]);
        bool straight = true;
        for (int p : c.points)
            straight &= length(cross(points[p] - points[a], along)) < 1e-2;
        if (straight)
            out.push_back({(points[a] + points[b]) * 0.5, SnapKind::Midpoint});
    }
    return out;
}

std::vector<SnapPoint> placedPoints(const Node& node, const std::vector<SnapPoint>& local)
{
    std::vector<SnapPoint> out = local;
    if (node.kind == ShapeKind::Box)
        for (int axis = 0; axis < 3; ++axis)
            for (double side : {-0.5, 0.5}) {
                Vec3 p;
                p[axis] = side * node.size[axis];
                out.push_back({p, SnapKind::FaceCentre});
            }
    const Affine a = node.transform();
    for (SnapPoint& s : out)
        s.position = a.apply(s.position);
    return out;
}

std::optional<AlignSnap> alignSnap(const Bounds& moving, const std::vector<Bounds>& others,
                                   int axis, double tolerance)
{
    std::optional<AlignSnap> best;
    const double mine[] = {moving.min[axis], moving.center()[axis], moving.max[axis]};
    for (const Bounds& b : others) {
        const double theirs[] = {b.min[axis], b.center()[axis], b.max[axis]};
        for (double m : mine)
            for (double t : theirs)
                if (std::abs(t - m) <= tolerance &&
                    (!best || std::abs(t - m) < std::abs(best->shift)))
                    best = AlignSnap{t - m, t, b};
    }
    return best;
}

} // namespace tf
