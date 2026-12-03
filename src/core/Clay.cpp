#include "core/Clay.h"

#include "core/ThreeMf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <unordered_map>

namespace tf {

namespace {

struct Grid {
    Vec3 origin;
    double h = 1;
    int nx = 0, ny = 0, nz = 0; // points
    std::size_t index(int i, int j, int k) const
    {
        return (std::size_t(k) * ny + j) * nx + i;
    }
    std::size_t size() const { return std::size_t(nx) * ny * nz; }
    Vec3 at(int i, int j, int k) const { return origin + Vec3{i * h, j * h, k * h}; }
};

// The point of the triangle abc closest to p (Ericson, Real-Time Collision Detection).
Vec3 closestOn(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
{
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0)
        return a;
    const Vec3 bp = p - b;
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3)
        return b;
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0)
        return a + ab * (d1 / (d1 - d3));
    const Vec3 cp = p - c;
    const double d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6)
        return c;
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0)
        return a + ac * (d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double denom = 1 / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

double distance2(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
{
    const Vec3 d = p - closestOn(p, a, b, c);
    return dot(d, d);
}

// Signed distance to a closed surface (negative inside), exact within `band`
// of it and clamped beyond.
std::vector<float> distanceField(const Grid& g, const MeshData& mesh, double band)
{
    std::vector<float> field(g.size(), float(band));
    // Where rays along x cross the surface, with which way they crossed.
    std::vector<std::vector<std::pair<double, int>>> crossings(std::size_t(g.ny) * g.nz);
    const double nudgeY = g.h * 1.37e-4, nudgeZ = g.h * 2.11e-4; // dodge corners and edges

    auto cell = [&](double v, double origin, int count) {
        return std::clamp(int(std::floor((v - origin) / g.h)), 0, count - 1);
    };
    for (std::size_t t = 0; t < mesh.triangles.size(); t += 3) {
        Vec3 v[3];
        Bounds b;
        for (int k = 0; k < 3; ++k) {
            const std::size_t i = mesh.triangles[t + k] * 3;
            v[k] = {mesh.vertices[i], mesh.vertices[i + 1], mesh.vertices[i + 2]};
            b.add(v[k]);
        }
        for (int k = cell(b.min.z - band, g.origin.z, g.nz);
             k <= cell(b.max.z + band + g.h, g.origin.z, g.nz); ++k)
            for (int j = cell(b.min.y - band, g.origin.y, g.ny);
                 j <= cell(b.max.y + band + g.h, g.origin.y, g.ny); ++j)
                for (int i = cell(b.min.x - band, g.origin.x, g.nx);
                     i <= cell(b.max.x + band + g.h, g.origin.x, g.nx); ++i) {
                    float& value = field[g.index(i, j, k)];
                    const double d2 = distance2(g.at(i, j, k), v[0], v[1], v[2]);
                    if (d2 < double(value) * value)
                        value = float(std::sqrt(d2));
                }

        // Twice the signed area seen along x.
        const double area = (v[1].y - v[0].y) * (v[2].z - v[0].z) -
                            (v[1].z - v[0].z) * (v[2].y - v[0].y);
        if (std::abs(area) < 1e-12)
            continue;
        for (int k = cell(b.min.z, g.origin.z, g.nz); k <= cell(b.max.z + g.h, g.origin.z, g.nz);
             ++k)
            for (int j = cell(b.min.y, g.origin.y, g.ny);
                 j <= cell(b.max.y + g.h, g.origin.y, g.ny); ++j) {
                const double y = g.origin.y + j * g.h + nudgeY, z = g.origin.z + k * g.h + nudgeZ;
                double w[3];
                bool inside = true;
                for (int e = 0; e < 3 && inside; ++e) {
                    const Vec3 &p = v[(e + 1) % 3], &q = v[(e + 2) % 3];
                    w[e] = ((p.y - y) * (q.z - z) - (p.z - z) * (q.y - y)) / area;
                    inside = w[e] >= 0;
                }
                if (inside)
                    crossings[std::size_t(k) * g.ny + j].push_back(
                        {w[0] * v[0].x + w[1] * v[1].x + w[2] * v[2].x, area > 0 ? 1 : -1});
            }
    }

    // Inside wherever the surface winds around the point, so overlaps stay solid.
    for (int k = 0; k < g.nz; ++k)
        for (int j = 0; j < g.ny; ++j) {
            auto& row = crossings[std::size_t(k) * g.ny + j];
            std::sort(row.begin(), row.end());
            std::size_t next = 0;
            int winding = 0;
            for (int i = 0; i < g.nx; ++i) {
                const double x = g.origin.x + i * g.h;
                while (next < row.size() && row[next].first < x)
                    winding += row[next++].second;
                if (winding != 0)
                    field[g.index(i, j, k)] = -field[g.index(i, j, k)];
            }
        }
    return field;
}

float smoothMin(float a, float b, float k)
{
    if (k <= 0)
        return std::min(a, b);
    const float h = std::max(k - std::abs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

// The surface where the field crosses zero (marching cubes, with the case table
// worked out from the cube's faces so neighbouring cubes always agree).
ClayMesh surfaceOf(const Grid& g, const std::vector<float>& field)
{
    // Corner n has offset (n&1, n>>1&1, n>>2&1). Faces list corners anticlockwise
    // seen from outside the cube.
    static constexpr int faces[6][4] = {{0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4},
                                        {2, 6, 7, 3}, {0, 2, 3, 1}, {4, 5, 7, 6}};
    // The twelve cube edges: lower corner and axis.
    static constexpr int edges[12][2] = {{0, 0}, {2, 0}, {4, 0}, {6, 0}, {0, 1}, {1, 1},
                                         {4, 1}, {5, 1}, {0, 2}, {1, 2}, {2, 2}, {3, 2}};
    int edgeOf[8][8] = {};
    int facesOf[12] = {};
    for (int e = 0; e < 12; ++e) {
        const int a = edges[e][0], b = a | (1 << edges[e][1]);
        edgeOf[a][b] = edgeOf[b][a] = e;
    }
    for (int f = 0; f < 6; ++f)
        for (int c = 0; c < 4; ++c)
            facesOf[edgeOf[faces[f][c]][faces[f][(c + 1) % 4]]] |= 1 << f;

    ClayMesh out;
    std::unordered_map<std::size_t, std::uint32_t> onEdge;
    auto addVertex = [&](const Vec3& p) {
        out.vertices.insert(out.vertices.end(), {float(p.x), float(p.y), float(p.z)});
        return std::uint32_t(out.vertices.size() / 3 - 1);
    };
    for (int k = 0; k + 1 < g.nz; ++k)
        for (int j = 0; j + 1 < g.ny; ++j)
            for (int i = 0; i + 1 < g.nx; ++i) {
                float value[8];
                bool inside[8];
                int count = 0;
                for (int c = 0; c < 8; ++c) {
                    value[c] = field[g.index(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2 & 1))];
                    inside[c] = value[c] < 0;
                    count += inside[c];
                }
                if (count == 0 || count == 8)
                    continue;
                // On each face, join where the boundary enters the inside to
                // where it next leaves it.
                int next[12];
                std::fill(std::begin(next), std::end(next), -1);
                for (const auto& face : faces)
                    for (int c = 0; c < 4; ++c) {
                        if (inside[face[c]] || !inside[face[(c + 1) % 4]])
                            continue;
                        int d = (c + 1) % 4;
                        while (inside[face[(d + 1) % 4]])
                            d = (d + 1) % 4;
                        next[edgeOf[face[c]][face[(c + 1) % 4]]] =
                            edgeOf[face[d]][face[(d + 1) % 4]];
                    }
                auto vertexOn = [&](int e) {
                    const int a = edges[e][0], axis = edges[e][1], b = a | (1 << axis);
                    const int x = i + (a & 1), y = j + (a >> 1 & 1), z = k + (a >> 2 & 1);
                    const std::size_t key = g.index(x, y, z) * 3 + axis;
                    if (const auto it = onEdge.find(key); it != onEdge.end())
                        return it->second;
                    // Kept off the corners so no triangle collapses.
                    const double t =
                        std::clamp(double(value[a]) / (value[a] - value[b]), 0.05, 0.95);
                    Vec3 p = g.at(x, y, z);
                    p[axis] += t * g.h;
                    return onEdge[key] = addVertex(p);
                };
                bool done[12] = {};
                for (int start = 0; start < 12; ++start) {
                    if (next[start] < 0 || done[start])
                        continue;
                    std::vector<int> loop;
                    for (int e = start; !done[e]; e = next[e]) {
                        done[e] = true;
                        loop.push_back(e);
                    }
                    const int n = int(loop.size());
                    // Fan from a corner whose diagonals cross the cube's inside; a
                    // diagonal lying in a face could clash with the next cube.
                    int hub = -1;
                    for (int h = 0; h < n && hub < 0; ++h) {
                        bool clear = true;
                        for (int s = 2; s < n - 1; ++s)
                            clear &= (facesOf[loop[h]] & facesOf[loop[(h + s) % n]]) == 0;
                        if (clear)
                            hub = h;
                    }
                    std::vector<std::uint32_t> ids;
                    for (int e : loop)
                        ids.push_back(vertexOn(e));
                    if (hub >= 0) {
                        for (int s = 1; s + 1 < n; ++s)
                            out.triangles.insert(out.triangles.end(),
                                                 {ids[hub], ids[(hub + s) % n],
                                                  ids[(hub + s + 1) % n]});
                    } else {
                        Vec3 middle;
                        for (std::uint32_t id : ids)
                            middle = middle + Vec3{out.vertices[3 * id], out.vertices[3 * id + 1],
                                                   out.vertices[3 * id + 2]};
                        const std::uint32_t centre = addVertex(middle * (1.0 / n));
                        for (int s = 0; s < n; ++s)
                            out.triangles.insert(out.triangles.end(),
                                                 {centre, ids[s], ids[(s + 1) % n]});
                    }
                }
            }

    // Face the triangles outwards.
    double six = 0;
    for (std::size_t t = 0; t < out.triangles.size(); t += 3) {
        Vec3 v[3];
        for (int c = 0; c < 3; ++c) {
            const std::size_t i = out.triangles[t + c] * 3;
            v[c] = {out.vertices[i], out.vertices[i + 1], out.vertices[i + 2]};
        }
        six += dot(v[0], cross(v[1], v[2]));
    }
    if (six < 0)
        for (std::size_t t = 0; t < out.triangles.size(); t += 3)
            std::swap(out.triangles[t + 1], out.triangles[t + 2]);
    return out;
}

std::vector<std::vector<std::uint32_t>> neighboursOf(const ClayMesh& mesh)
{
    std::vector<std::vector<std::uint32_t>> out(mesh.vertices.size() / 3);
    for (std::size_t t = 0; t < mesh.triangles.size(); t += 3)
        for (int k = 0; k < 3; ++k) { // each edge is walked once each way
            out[mesh.triangles[t + k]].push_back(mesh.triangles[t + (k + 1) % 3]);
        }
    return out;
}

// Taubin smoothing: takes out the grid's ripples without shrinking.
void relax(ClayMesh& mesh, int rounds)
{
    const auto neighbours = neighboursOf(mesh);
    std::vector<float> next = mesh.vertices;
    for (int r = 0; r < rounds * 2; ++r) {
        const float factor = r % 2 ? -0.53f : 0.5f;
        for (std::size_t i = 0; i < neighbours.size(); ++i) {
            if (neighbours[i].empty())
                continue;
            for (int d = 0; d < 3; ++d) {
                float sum = 0;
                for (std::uint32_t n : neighbours[i])
                    sum += mesh.vertices[3 * n + d];
                const float p = mesh.vertices[3 * i + d];
                next[3 * i + d] = p + factor * (sum / float(neighbours[i].size()) - p);
            }
        }
        mesh.vertices = next;
    }
}

double falloff(double distance, double radius)
{
    if (distance >= radius)
        return 0;
    const double q = 1 - (distance * distance) / (radius * radius);
    return q * q;
}

} // namespace

ClayMesh blendClay(const std::vector<NodePtr>& nodes, double softness, int detail)
{
    if (!std::isfinite(softness) || softness < 0 || softness > 1000)
        throw GeometryError("The softness is out of range.");
    detail = std::clamp(detail, 16, 160);
    Bounds all;
    for (const auto& n : nodes)
        if (!n->hole) {
            const Bounds b = worldBounds(*n);
            all.add(b.min);
            all.add(b.max);
        }
    if (!all.valid())
        throw GeometryError("Select at least one solid object to make clay from.");
    const Vec3 size = all.size();
    const double longest = std::max({size.x, size.y, size.z});
    Grid g;
    g.h = longest / detail;
    const double k = std::min(softness, longest / 4);
    const double band = k + 2 * g.h, pad = k * 0.5 + 3 * g.h;
    g.origin = all.min - Vec3{pad, pad, pad};
    g.nx = int((size.x + 2 * pad) / g.h) + 2;
    g.ny = int((size.y + 2 * pad) / g.h) + 2;
    g.nz = int((size.z + 2 * pad) / g.h) + 2;
    if (g.size() > 8'000'000)
        throw GeometryError("That is too much detail for this size. Choose less detail or "
                            "less softness.");

    std::vector<float> field(g.size(), float(band));
    for (const bool holes : {false, true})
        for (const auto& n : nodes) {
            if (n->hole != holes)
                continue;
            if (n->kind == ShapeKind::Imported && n->model && n->model->isMesh() &&
                !n->model->watertight)
                throw GeometryError("One of these meshes is not closed, so it cannot become "
                                    "clay.");
            const std::vector<float> one = distanceField(g, tessellate3d(*n), band);
            for (std::size_t i = 0; i < field.size(); ++i)
                field[i] = holes ? -smoothMin(-field[i], one[i], float(k))
                                 : smoothMin(field[i], one[i], float(k));
        }
    ClayMesh out = surfaceOf(g, field);
    if (out.triangles.empty())
        throw GeometryError("Nothing was left. The shapes may be thinner than the detail can "
                            "show: choose more detail.");
    if (out.triangles.size() / 3 > 400'000)
        throw GeometryError("That makes too fine a skin. Choose less detail.");
    relax(out, 4);
    return out;
}

void setClay(Node& node, const ClayMesh& mesh)
{
    Bounds b;
    for (std::size_t i = 0; i < mesh.vertices.size(); i += 3)
        b.add(Vec3{mesh.vertices[i], mesh.vertices[i + 1], mesh.vertices[i + 2]});
    auto model = makeMeshModel(mesh.vertices, mesh.triangles, true);
    node.kind = ShapeKind::Imported;
    node.clay = true;
    node.thread.reset();
    node.text.clear();
    node.children.clear();
    node.size = model->size;
    node.model = std::move(model);
    node.position = b.center();
    node.rotation = {};
    node.scale = {1, 1, 1};
}

Node makeClayNode(const ClayMesh& mesh)
{
    Node n;
    n.name = "Clay";
    n.color = {0.80f, 0.55f, 0.42f};
    setClay(n, mesh);
    return n;
}

ClayMesh clayOf(const Node& node)
{
    MeshData placed = tessellate3d(node);
    return {std::move(placed.vertices), std::move(placed.triangles)};
}

// ---- sculpting ------------------------------------------------------------

ClaySculpt::ClaySculpt(ClayMesh mesh) : mesh_(std::move(mesh))
{
    neighbours_ = neighboursOf(mesh_);
    faces_.resize(mesh_.vertices.size() / 3);
    for (std::size_t t = 0; t < mesh_.triangles.size(); ++t)
        faces_[mesh_.triangles[t]].push_back(std::uint32_t(t / 3));
    updateNormals();
}

Vec3 ClaySculpt::nearest(const Vec3& p) const
{
    Vec3 best = p;
    double least = 1e300;
    for (std::size_t t = 0; t < mesh_.triangles.size(); t += 3) {
        const Vec3 q = closestOn(p, point(mesh_.triangles[t]), point(mesh_.triangles[t + 1]),
                                 point(mesh_.triangles[t + 2]));
        const double d = dot(q - p, q - p);
        if (d < least) {
            least = d;
            best = q;
        }
    }
    return best;
}

void ClaySculpt::findNeighbours(std::uint32_t i)
{
    neighbours_[i].clear();
    for (std::uint32_t f : faces_[i])
        for (int k = 0; k < 3; ++k)
            if (mesh_.triangles[3 * f + k] == i)
                neighbours_[i].push_back(mesh_.triangles[3 * f + (k + 1) % 3]);
}

// Put a point in the middle of the side ab, turning the two triangles that
// share it into four.
void ClaySculpt::splitEdge(std::uint32_t a, std::uint32_t b, std::vector<std::uint32_t>& changed)
{
    // The new point follows the curve of the surface, so rounds stay round.
    const Vec3 pa = point(a), pb = point(b), na = normal(a), nb = normal(b);
    const Vec3 middle =
        (pa + pb) * 0.5 - (na * dot(pb - pa, na) + nb * dot(pa - pb, nb)) * 0.125;
    const Vec3 facing = normalized(na + nb);
    const auto m = std::uint32_t(mesh_.vertices.size() / 3);
    for (int d = 0; d < 3; ++d) {
        mesh_.vertices.push_back(float(middle[d]));
        normals_.push_back(float(facing[d]));
    }
    faces_.emplace_back();
    neighbours_.emplace_back();

    std::vector<std::uint32_t> shared;
    for (std::uint32_t f : faces_[a])
        for (int k = 0; k < 3; ++k)
            if (mesh_.triangles[3 * f + k] == b)
                shared.push_back(f);
    std::vector<std::uint32_t> around{a, b, m};
    for (std::uint32_t f : shared) {
        const auto g = std::uint32_t(mesh_.triangles.size() / 3);
        std::uint32_t other = 0;
        std::array<std::uint32_t, 3> half;
        for (int k = 0; k < 3; ++k) {
            std::uint32_t& v = mesh_.triangles[3 * f + k];
            half[k] = v == a ? m : v;
            if (v != a && v != b)
                other = v;
            if (v == b)
                v = m; // f keeps the half next to a
        }
        mesh_.triangles.insert(mesh_.triangles.end(), half.begin(), half.end());
        std::replace(faces_[b].begin(), faces_[b].end(), f, g);
        faces_[m].push_back(f);
        faces_[m].push_back(g);
        faces_[other].push_back(g);
        around.push_back(other);
        changed.push_back(f);
        changed.push_back(g);
    }
    for (std::uint32_t i : around)
        findNeighbours(i);
}

void ClaySculpt::addDetail(const Vec3& centre, double radius)
{
    // Five sides across the brush's radius is enough to give it its shape.
    const double longest = std::max(radius / 5, 0.1);
    const Vec3 other = mirror_ ? mirrored(centre) : centre;
    // Sides ordered by length, with ties settled the same way from both sides.
    using Side = std::tuple<double, std::uint32_t, std::uint32_t>;
    const auto longestSide = [&](std::uint32_t f) {
        Side best{-1, 0, 0};
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = mesh_.triangles[3 * f + k],
                                b = mesh_.triangles[3 * f + (k + 1) % 3];
            const Vec3 d = point(a) - point(b);
            best = std::max(best, Side{dot(d, d), std::min(a, b), std::max(a, b)});
        }
        return best;
    };
    const auto wants = [&](std::uint32_t f) {
        if (std::get<0>(longestSide(f)) <= longest * longest)
            return false;
        const Vec3 a = point(mesh_.triangles[3 * f]), b = point(mesh_.triangles[3 * f + 1]),
                   c = point(mesh_.triangles[3 * f + 2]);
        return distance2(centre, a, b, c) < radius * radius ||
               (mirror_ && distance2(other, a, b, c) < radius * radius);
    };

    std::vector<std::uint32_t> waiting;
    for (std::uint32_t f = 0; f < mesh_.triangles.size() / 3; ++f)
        if (wants(f))
            waiting.push_back(f);
    while (!waiting.empty()) {
        const std::uint32_t first = waiting.back();
        waiting.pop_back();
        if (!wants(first))
            continue;
        if (mesh_.vertices.size() / 3 >= kMostPoints) {
            full_ = true;
            return;
        }
        // Walk to a side that is the longest of both its triangles before
        // splitting it: this keeps the triangles from turning into slivers.
        std::uint32_t f = first;
        Side side = longestSide(f);
        for (bool walking = true; walking;) {
            walking = false;
            const auto [len, a, b] = side;
            for (std::uint32_t g : faces_[a]) {
                if (g == f || (mesh_.triangles[3 * g] != b && mesh_.triangles[3 * g + 1] != b &&
                               mesh_.triangles[3 * g + 2] != b))
                    continue;
                if (const Side next = longestSide(g); next > side) {
                    f = g;
                    side = next;
                    walking = true;
                }
                break;
            }
        }
        waiting.push_back(first);
        splitEdge(std::get<1>(side), std::get<2>(side), waiting);
    }
}

Vec3 ClaySculpt::point(std::uint32_t i) const
{
    return {mesh_.vertices[3 * i], mesh_.vertices[3 * i + 1], mesh_.vertices[3 * i + 2]};
}

Vec3 ClaySculpt::normal(std::uint32_t i) const
{
    return {normals_[3 * i], normals_[3 * i + 1], normals_[3 * i + 2]};
}

void ClaySculpt::move(std::uint32_t i, const Vec3& to)
{
    for (int d = 0; d < 3; ++d)
        mesh_.vertices[3 * i + d] = float(to[d]);
}

Vec3 ClaySculpt::mirrored(const Vec3& p) const
{
    return {2 * *mirror_ - p.x, p.y, p.z};
}

void ClaySculpt::updateNormals()
{
    std::vector<Vec3> sum(mesh_.vertices.size() / 3);
    for (std::size_t t = 0; t < mesh_.triangles.size(); t += 3) {
        const std::uint32_t a = mesh_.triangles[t], b = mesh_.triangles[t + 1],
                            c = mesh_.triangles[t + 2];
        const Vec3 n = cross(point(b) - point(a), point(c) - point(a)); // area weighted
        for (std::uint32_t i : {a, b, c})
            sum[i] = sum[i] + n;
    }
    normals_.resize(mesh_.vertices.size());
    for (std::size_t i = 0; i < sum.size(); ++i) {
        const Vec3 n = normalized(sum[i]);
        for (int d = 0; d < 3; ++d)
            normals_[3 * i + d] = float(n[d]);
    }
}

std::optional<ClaySculpt::Hit> ClaySculpt::raycast(const Vec3& origin, const Vec3& dir) const
{
    std::optional<Hit> best;
    for (std::size_t t = 0; t < mesh_.triangles.size(); t += 3) {
        const Vec3 a = point(mesh_.triangles[t]);
        const Vec3 e1 = point(mesh_.triangles[t + 1]) - a, e2 = point(mesh_.triangles[t + 2]) - a;
        const Vec3 p = cross(dir, e2);
        const double det = dot(e1, p);
        if (std::abs(det) < 1e-12)
            continue;
        const Vec3 s = origin - a;
        const double u = dot(s, p) / det;
        if (u < 0 || u > 1)
            continue;
        const Vec3 q = cross(s, e1);
        const double v = dot(dir, q) / det;
        if (v < 0 || u + v > 1)
            continue;
        const double d = dot(e2, q) / det;
        if (d > 0 && (!best || d < best->distance))
            best = Hit{origin + dir * d, normalized(cross(e1, e2)), d};
    }
    return best;
}

void ClaySculpt::dab(Brush brush, const Vec3& centre, double radius, double strength)
{
    if (radius <= 0 || brush == Brush::Grab)
        return;
    strength = std::clamp(strength, 0.0, 1.0);
    // Smoothing and flattening take detail away, so they need no more of it.
    if (addDetail_ && brush != Brush::Smooth && brush != Brush::Flatten) {
        addDetail(centre, radius);
        updateNormals();
    }
    const std::uint32_t count = std::uint32_t(mesh_.vertices.size() / 3);

    // The surface under the brush: its middle and the way it faces.
    Vec3 middle, facing;
    double total = 0;
    std::vector<std::array<double, 2>> weight(count, {0, 0});
    std::vector<std::uint32_t> touched;
    const Vec3 other = mirror_ ? mirrored(centre) : centre;
    for (std::uint32_t i = 0; i < count; ++i) {
        const Vec3 p = point(i);
        const double a = falloff(length(p - centre), radius);
        const double b = mirror_ ? falloff(length(p - other), radius) : 0;
        if (a <= 0 && b <= 0)
            continue;
        weight[i] = {a, b};
        touched.push_back(i);
        middle = middle + p * a;
        facing = facing + normal(i) * a;
        total += a;
    }
    if (total <= 0)
        return;
    middle = middle * (1 / total);
    facing = normalized(facing);

    auto flip = [](const Vec3& v) { return Vec3{-v.x, v.y, v.z}; };
    std::vector<Vec3> moved;
    moved.reserve(touched.size());
    for (std::uint32_t i : touched) {
        const Vec3 p = point(i);
        const auto [a, b] = weight[i];
        // How the brush would move this point, seen from one side of the mirror.
        auto shift = [&](bool image) -> Vec3 {
            const Vec3 n = image ? flip(facing) : facing;
            // Along the surface, towards the middle of the brush.
            const auto inwards = [&] {
                const Vec3 to = (image ? other : centre) - p;
                return to - n * dot(to, n);
            };
            // Sharper than the other brushes: most of it right at the middle.
            const auto line = [&](double up) {
                const double w = image ? b : a;
                return n * (up * radius * 0.3 * strength * w) + inwards() * (0.12 * strength);
            };
            switch (brush) {
            case Brush::Pull: return n * (radius * 0.12 * strength);
            case Brush::Push: return n * (-radius * 0.12 * strength);
            case Brush::Puff: return normal(i) * (radius * 0.08 * strength);
            case Brush::Smooth: {
                Vec3 sum;
                for (std::uint32_t j : neighbours_[i])
                    sum = sum + point(j);
                return (sum * (1.0 / double(neighbours_[i].size())) - p) * strength;
            }
            case Brush::Flatten: {
                const Vec3 on = image ? mirrored(middle) : middle;
                return n * (-dot(p - on, n) * strength);
            }
            case Brush::Crease: return line(-1);
            case Brush::Ridge: return line(1);
            case Brush::Pinch: return inwards() * (0.25 * strength);
            case Brush::Grab: break;
            }
            return {};
        };
        // Both images blend smoothly where they meet on the mirror.
        Vec3 d = shift(false) * a;
        if (b > 0)
            d = d + shift(true) * b;
        moved.push_back(p + d * (std::max(a, b) / (a + b)));
    }
    for (std::size_t k = 0; k < touched.size(); ++k)
        move(touched[k], moved[k]);
    updateNormals();
}

void ClaySculpt::beginGrab(const Vec3& centre, double radius)
{
    held_.clear();
    grabCentre_ = centre;
    grabbed_ = {};
    grabRadius_ = radius;
    if (addDetail_ && radius > 0) {
        addDetail(centre, radius);
        updateNormals();
    }
    const Vec3 other = mirror_ ? mirrored(centre) : centre;
    for (std::uint32_t i = 0; i < mesh_.vertices.size() / 3; ++i) {
        const Vec3 p = point(i);
        const double a = falloff(length(p - centre), radius);
        const double b = mirror_ ? falloff(length(p - other), radius) : 0;
        if (a > 0 || b > 0)
            held_.push_back({i, p, a, b});
    }
}

void ClaySculpt::grab(const Vec3& delta)
{
    grabbed_ = delta;
    const Vec3 image{-delta.x, delta.y, delta.z};
    for (const Held& h : held_) {
        const Vec3 d = delta * h.near + image * h.far;
        move(h.vertex, h.start + d * (std::max(h.near, h.far) / (h.near + h.far)));
    }
    updateNormals();
}

void ClaySculpt::endGrab()
{
    const bool moved = !held_.empty() && length(grabbed_) > 0;
    held_.clear();
    if (!addDetail_ || !moved)
        return;
    // Both where the hold was and where it ended up.
    addDetail(grabCentre_, grabRadius_);
    addDetail(grabCentre_ + grabbed_, grabRadius_);
    updateNormals();
}

} // namespace tf
