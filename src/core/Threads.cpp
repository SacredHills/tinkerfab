#include "core/Threads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace tf {

namespace {

// The thread is built directly as a closed triangle surface: a stack of rings
// that all share the same angles, so every part joins the next without a seam.
class Surface {
public:
    using Ring = std::vector<std::uint32_t>;

    explicit Surface(int sides) : n_(sides) {}

    int sides() const { return n_; }
    double angle(int i) const { return 2 * kPi * i / n_; }

    std::uint32_t vertex(double r, int i, double z)
    {
        vertices_.insert(vertices_.end(), {float(r * std::cos(angle(i))),
                                           float(r * std::sin(angle(i))), float(z)});
        return std::uint32_t(vertices_.size() / 3 - 1);
    }
    template <class Radius> Ring ring(const Radius& radius, double z)
    {
        Ring out;
        for (int i = 0; i < n_; ++i)
            out.push_back(vertex(radius(angle(i)), i, z));
        return out;
    }
    Ring circle(double r, double z)
    {
        return ring([r](double) { return r; }, z);
    }
    Ring hexagon(double flats, double z)
    {
        return ring(
            [flats](double a) {
                return flats / 2 / std::cos(std::fmod(a, kPi / 3) - kPi / 6);
            },
            z);
    }
    void triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c)
    {
        if (a != b && b != c && a != c)
            triangles_.insert(triangles_.end(), {a, b, c});
    }
    // Rings are walked so the outline of the cross-section runs anticlockwise
    // (out along the bottom, up the outside, back in along the top).
    void join(const Ring& from, const Ring& to)
    {
        for (int i = 0; i < n_; ++i) {
            const int j = (i + 1) % n_;
            triangle(from[i], from[j], to[j]);
            triangle(from[i], to[j], to[i]);
        }
    }
    // Close a ring with a point on the axis, below the solid or above it.
    void cap(const Ring& ring, double z, bool top)
    {
        vertices_.insert(vertices_.end(), {0.0f, 0.0f, float(z)});
        const auto centre = std::uint32_t(vertices_.size() / 3 - 1);
        for (int i = 0; i < n_; ++i) {
            const int j = (i + 1) % n_;
            if (top)
                triangle(centre, ring[i], ring[j]);
            else
                triangle(centre, ring[j], ring[i]);
        }
    }

    std::shared_ptr<const ImportedModel> model(bool mirrored)
    {
        if (mirrored) { // left hand: reflect, then turn the triangles back out
            for (std::size_t i = 1; i < vertices_.size(); i += 3)
                vertices_[i] = -vertices_[i];
            for (std::size_t i = 0; i < triangles_.size(); i += 3)
                std::swap(triangles_[i + 1], triangles_[i + 2]);
        }
        return makeMeshModel(std::move(vertices_), std::move(triangles_));
    }

private:
    int n_;
    std::vector<float> vertices_;
    std::vector<std::uint32_t> triangles_;
};

// The basic 60 degree profile over one pitch, u in [0, 1): crest flat an eighth
// wide, root flat a quarter wide. Returns 1 at the crest and 0 at the root.
double profile(double u)
{
    u -= std::floor(u);
    const double v = std::min(u, 1 - u) * 16; // sixteenths from the crest centre
    return v <= 1 ? 1 : v >= 6 ? 0 : (6 - v) / 5;
}

// The wavy cylinder from z0 to z1. `limit` trims the radius near the ends.
// Returns its first and last rings.
template <class Limit>
std::pair<Surface::Ring, Surface::Ring> threadWall(Surface& s, const ThreadSpec& spec,
                                                   double grow, double z0, double z1,
                                                   const Limit& limit, bool inward)
{
    const double p = spec.pitch, major = spec.diameter / 2, depth = 0.5413 * p;
    const int n = s.sides();
    // Rows follow the helix along the four corners of the profile.
    const double corner[4] = {1.0 / 16, 6.0 / 16, 10.0 / 16, 15.0 / 16};
    const int first = int(std::floor((z0 / p) - 2)) * 4;
    const int last = int(std::ceil((z1 / p) + 1)) * 4;
    std::vector<std::map<long long, std::uint32_t>> made(n); // welds clamped rows
    auto at = [&](int row, int i) {
        if (i == n) { // one full turn on is one pitch up
            i = 0;
            row += 4;
        }
        const int turn = int(std::floor(row / 4.0));
        double z = (turn + corner[row - turn * 4] + double(i) / n) * p;
        if (z < z0 + 1e-3)
            z = z0;
        if (z > z1 - 1e-3)
            z = z1;
        const auto key = static_cast<long long>(std::llround(z * 1e5));
        if (const auto found = made[i].find(key); found != made[i].end())
            return found->second;
        const double r =
            limit(major - depth * (1 - profile(z / p - double(i) / n)) + grow, z);
        return made[i][key] = s.vertex(r, i, z);
    };
    for (int row = first; row < last; ++row)
        for (int i = 0; i < n; ++i) {
            const auto a = at(row, i), b = at(row, i + 1), c = at(row + 1, i + 1),
                       d = at(row + 1, i);
            if (inward) {
                s.triangle(a, c, b);
                s.triangle(a, d, c);
            } else {
                s.triangle(a, b, c);
                s.triangle(a, c, d);
            }
        }
    Surface::Ring bottom, top;
    for (int i = 0; i < n; ++i) {
        bottom.push_back(made[i].begin()->second);
        top.push_back(made[i].rbegin()->second);
    }
    return {bottom, top};
}

void check(const ThreadSpec& s)
{
    auto within = [](double v, double low, double high) {
        return std::isfinite(v) && v >= low && v <= high;
    };
    if (!within(s.diameter, 1.5, 200))
        throw GeometryError("The thread diameter must be between 1.5 and 200 mm.");
    if (!within(s.pitch, 0.25, std::min(20.0, s.diameter / 2)))
        throw GeometryError("The pitch must be at least 0.25 mm and no more than half the "
                            "diameter.");
    if (!within(s.length, std::max(1.0, s.pitch), 1000) || s.length / s.pitch > 150)
        throw GeometryError("The length must be at least one pitch and no more than 150 turns.");
    if (!within(s.gap, 0, 1))
        throw GeometryError("The fit gap must be between 0 and 1 mm.");
    const double room = s.diameter / 2 + 0.4;
    if (s.type == ThreadSpec::Type::Nut && !within(s.headWidth / 2, room + s.gap, 500))
        throw GeometryError("The nut must be wider than the thread, with some wall to spare.");
    if (s.type == ThreadSpec::Type::Screw && s.head != ThreadSpec::Head::None) {
        if (!within(s.headWidth / 2, room, 500))
            throw GeometryError("The head must be wider than the thread.");
        if (s.head != ThreadSpec::Head::Countersunk && !within(s.headHeight, 0.5, 500))
            throw GeometryError("The head height must be at least 0.5 mm.");
    }
}

std::shared_ptr<const ImportedModel> build(const ThreadSpec& spec)
{
    check(spec);
    using Type = ThreadSpec::Type;
    using Head = ThreadSpec::Head;
    // Fewer sides for long fine threads, to stay quick to combine.
    Surface s(spec.length / spec.pitch > 30 ? 48 : 72);
    const double major = spec.diameter / 2, depth = 0.5413 * spec.pitch;

    if (spec.type == Type::Nut) {
        const double h = spec.length, g = spec.gap;
        // A countersink at both faces lets the screw start.
        auto countersink = [&](double r, double z) {
            return std::max(r, major + g - std::min(z, h - z));
        };
        const auto inner = threadWall(s, spec, g, 0, h, countersink, true);
        const auto low = s.hexagon(spec.headWidth, 0), high = s.hexagon(spec.headWidth, h);
        s.join(inner.first, low);
        s.join(low, high);
        s.join(high, inner.second);
        return s.model(spec.leftHand);
    }

    double base = 0; // where the thread starts
    if (spec.type == Type::Screw && spec.head != Head::None)
        base = spec.head == Head::Countersunk ? spec.headWidth / 2 - major : spec.headHeight;
    const double top = base + spec.length;
    const bool screw = spec.type == Type::Screw;
    const double chamferFrom = major - depth;
    auto tip = [&](double r, double z) {
        if (!screw)
            return r;
        double out = std::min(r, chamferFrom + (top - z) + 0.15 * spec.pitch);
        if (spec.head == Head::None) // a plain rod is pointed at both ends
            out = std::min(out, chamferFrom + (z - base) + 0.15 * spec.pitch);
        return out;
    };
    const auto wall = threadWall(s, spec, screw ? 0 : spec.gap, base, top, tip, false);
    s.cap(wall.second, top, true);

    if (base == 0) {
        s.cap(wall.first, 0, false);
        return s.model(spec.leftHand);
    }

    // The head, with a hex key recess in socket and countersunk screws.
    const bool recessed = spec.head != Head::Hex;
    Surface::Ring face;
    if (spec.head == Head::Hex)
        face = s.hexagon(spec.headWidth, 0);
    else
        face = s.circle(spec.headWidth / 2, 0);
    if (recessed) {
        const double key = spec.diameter * (spec.head == Head::Socket ? 0.8 : 0.6);
        const double deep = base * (spec.head == Head::Socket ? 0.6 : 0.75);
        const auto floor = s.hexagon(key, deep), mouth = s.hexagon(key, 0);
        s.cap(floor, deep, false);
        s.join(floor, mouth);
        s.join(mouth, face);
    } else {
        s.cap(face, 0, false);
    }
    if (spec.head == Head::Countersunk) {
        s.join(face, wall.first);
    } else {
        const auto shoulder = spec.head == Head::Hex ? s.hexagon(spec.headWidth, base)
                                                     : s.circle(spec.headWidth / 2, base);
        s.join(face, shoulder);
        s.join(shoulder, wall.first);
    }
    return s.model(spec.leftHand);
}

} // namespace

const std::vector<ThreadPreset>& threadPresets()
{
    static const std::vector<ThreadPreset> presets{
        {"M3", 3, 0.5, 5.5},           {"M4", 4, 0.7, 7},
        {"M5", 5, 0.8, 8},             {"M6", 6, 1.0, 10},
        {"M8", 8, 1.25, 13},           {"M10", 10, 1.5, 17},
        {"M12", 12, 1.75, 19},         {"#4-40", 2.845, 0.635, 6.35},
        {"#6-32", 3.505, 0.794, 7.938}, {"#8-32", 4.166, 0.794, 8.731},
        {"#10-24", 4.826, 1.058, 9.525}, {"1/4-20", 6.35, 1.27, 11.113},
        {"5/16-18", 7.938, 1.411, 12.7}, {"3/8-16", 9.525, 1.588, 14.288},
        {"1/2-13", 12.7, 1.954, 19.05}};
    return presets;
}

void standardHead(ThreadSpec& spec, double flats)
{
    using Head = ThreadSpec::Head;
    const double d = spec.diameter;
    if (spec.type == ThreadSpec::Type::Nut) {
        spec.headWidth = flats;
        spec.length = d * 0.85;
    } else if (spec.head == Head::Socket) {
        spec.headWidth = d * 1.6;
        spec.headHeight = d;
    } else if (spec.head == Head::Countersunk) {
        spec.headWidth = d * 2;
        spec.headHeight = d / 2;
    } else {
        spec.headWidth = flats;
        spec.headHeight = d * 0.65;
    }
}

void setThread(Node& node, const ThreadSpec& spec)
{
    auto model = build(spec);
    const bool fresh = !node.model;
    const double bottom = fresh ? 0 : node.position.z - node.size.z / 2;
    node.kind = ShapeKind::Imported;
    node.size = model->size;
    node.model = std::move(model);
    node.thread = std::make_shared<const ThreadSpec>(spec);
    node.position.z = bottom + node.size.z / 2;
}

Node makeThreadNode(const ThreadSpec& spec)
{
    Node n;
    n.name = spec.type == ThreadSpec::Type::Screw ? "Screw"
             : spec.type == ThreadSpec::Type::Nut ? "Nut"
                                                  : "Threaded hole";
    n.color = {0.62f, 0.66f, 0.72f};
    n.hole = spec.type == ThreadSpec::Type::Hole;
    setThread(n, spec);
    return n;
}

} // namespace tf
