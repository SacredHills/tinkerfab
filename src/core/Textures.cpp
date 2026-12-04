#include "core/Textures.h"
#include "core/Import.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>

#include <algorithm>
#include <cmath>

namespace tf {

namespace {

constexpr double kPi_ = 3.14159265358979323846;
constexpr int kMaxPieces = 600;

TopoDS_Shape prismOf(const std::vector<gp_Pnt>& corners, const gp_Vec& along)
{
    BRepBuilderAPI_MakePolygon polygon;
    for (const auto& p : corners)
        polygon.Add(p);
    polygon.Close();
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(polygon.Wire(), true).Face(), along)
        .Shape();
}

// How many pieces `piece` wide fit across `area` at `spacing`, at least one.
int fit(double area, double piece, double spacing)
{
    return std::max(1, int(std::floor((area - piece) / spacing + 1e-9)) + 1);
}

// Positions of a grid centred on the origin; `staggered` shifts every other row.
std::vector<std::pair<double, double>> grid(const TextureSpec& s, double pieceX, double pieceY,
                                            double stepX, double stepY, bool staggered)
{
    const int ny = fit(s.depth, pieceY, stepY);
    const int nx = fit(s.width - (staggered && ny > 1 ? stepX / 2 : 0), pieceX, stepX);
    if (double(nx) * ny > kMaxPieces)
        throw GeometryError("That makes too many pieces. Use wider spacing or a smaller area.");
    const double shift = staggered && ny > 1 ? stepX / 2 : 0;
    std::vector<std::pair<double, double>> out;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            out.emplace_back((i - (nx - 1) / 2.0) * stepX + (j % 2 ? shift : 0) - shift / 2,
                             (j - (ny - 1) / 2.0) * stepY);
    return out;
}

// A slab whose underside is a checkerboard of pointed teeth: pressed into a
// face as a hole, it leaves a diamond knurl.
Node diamondStamp(const TextureSpec& s)
{
    const double halfX = s.spacing / 2, halfY = s.spacing * 0.85;
    const int nx = std::max(2, int(std::ceil(s.width / halfX)));
    const int ny = std::max(2, int(std::ceil(s.depth / halfY)));
    if (double(nx) * ny > 3000)
        throw GeometryError("That knurl is too fine for this area. Use wider spacing.");
    const double flat = s.height / 2 + std::min(0.05, s.height / 10);

    std::vector<float> v;
    auto point = [&](double x, double y, double z) {
        v.insert(v.end(), {float(x), float(y), float(z)});
        return std::uint32_t(v.size() / 3 - 1);
    };
    auto x = [&](int i) { return -s.width / 2 + s.width * i / nx; };
    auto y = [&](int j) { return -s.depth / 2 + s.depth * j / ny; };
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            point(x(i), y(j), (i + j) % 2 ? flat : 0);
    auto at = [&](int i, int j) { return std::uint32_t(j * (nx + 1) + i); };
    std::vector<std::uint32_t> t;
    auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        t.insert(t.end(), {a, b, c});
    };
    for (int j = 0; j < ny; ++j) // facing down
        for (int i = 0; i < nx; ++i)
            if ((i + j) % 2) {
                triangle(at(i, j), at(i + 1, j + 1), at(i + 1, j));
                triangle(at(i, j), at(i, j + 1), at(i + 1, j + 1));
            } else {
                triangle(at(i, j), at(i, j + 1), at(i + 1, j));
                triangle(at(i + 1, j), at(i, j + 1), at(i + 1, j + 1));
            }

    // The rim, anticlockwise seen from above, walls up to a flat top.
    std::vector<std::uint32_t> rim;
    for (int i = 0; i < nx; ++i)
        rim.push_back(at(i, 0));
    for (int j = 0; j < ny; ++j)
        rim.push_back(at(nx, j));
    for (int i = nx; i > 0; --i)
        rim.push_back(at(i, ny));
    for (int j = ny; j > 0; --j)
        rim.push_back(at(0, j));
    std::vector<std::uint32_t> lid;
    for (std::uint32_t i : rim)
        lid.push_back(point(v[3 * i], v[3 * i + 1], s.height));
    const std::uint32_t middle = point(0, 0, s.height);
    for (std::size_t k = 0; k < rim.size(); ++k) {
        const std::size_t n = (k + 1) % rim.size();
        triangle(rim[k], rim[n], lid[n]);
        triangle(rim[k], lid[n], lid[k]);
        triangle(middle, lid[k], lid[n]);
    }

    Node mesh;
    mesh.kind = ShapeKind::Imported;
    mesh.model = makeMeshModel(std::move(v), std::move(t));
    mesh.size = mesh.model->size;
    return mesh;
}

} // namespace

TextureSpec textureDefaults(TextureType type)
{
    TextureSpec s;
    s.type = type;
    switch (type) {
    case TextureType::Ridges: s.spacing = 2, s.size = 0.8, s.height = 0.8; break;
    case TextureType::Diamond: s.spacing = 2, s.size = 0, s.height = 0.8; break;
    case TextureType::Dots: s.spacing = 4, s.size = 2, s.height = 2; break;
    case TextureType::Slots: s.spacing = 4, s.size = 2, s.height = 4; break;
    case TextureType::RoundHoles: s.spacing = 5, s.size = 3, s.height = 4; break;
    case TextureType::Honeycomb: s.spacing = 6, s.size = 5, s.height = 4; break;
    }
    return s;
}

bool textureStartsAsHole(TextureType type) { return type != TextureType::Dots; }

Node makeTextureNode(const TextureSpec& s)
{
    static const char* const names[] = {"Ridge grip",  "Diamond grip",    "Raised dots",
                                        "Slot vent",   "Round hole vent", "Honeycomb vent"};
    for (double v : {s.width, s.depth, s.spacing, s.height})
        if (!std::isfinite(v) || v < 0.2 || v > 1000)
            throw GeometryError("Sizes must be between 0.2 mm and 1000 mm.");
    const bool diamond = s.type == TextureType::Diamond;
    if (!diamond && (!std::isfinite(s.size) || s.size < 0.2 || s.size >= s.spacing + 1e-9))
        throw GeometryError("The piece size must be at least 0.2 mm and no more than the spacing.");
    if (!diamond && s.type != TextureType::Ridges && s.size > s.spacing - 0.1)
        throw GeometryError("Leave at least 0.1 mm between pieces: make the spacing wider.");
    if (!diamond && (s.size > s.width || (s.type != TextureType::Ridges &&
                                          s.type != TextureType::Slots && s.size > s.depth)))
        throw GeometryError("That does not fit in the area.");

    try {
        TopoDS_Shape shape;
        if (diamond) {
            shape = worldShape(diamondStamp(s));
        } else {
            // Separate pieces side by side: no booleans needed to make them.
            BRep_Builder builder;
            TopoDS_Compound all;
            builder.MakeCompound(all);
            const double r = s.size / 2, h = s.height;
            switch (s.type) {
            case TextureType::Ridges: // diamond-section bars: a V above and below
                for (auto [x, y] : grid(s, s.size, s.depth, s.spacing, s.depth * 2, false))
                    builder.Add(all, prismOf({{x, -s.depth / 2, 0},
                                              {x + r, -s.depth / 2, h / 2},
                                              {x, -s.depth / 2, h},
                                              {x - r, -s.depth / 2, h / 2}},
                                             {0, s.depth, 0}));
                break;
            case TextureType::Slots: { // round-ended, running front to back
                const double straight = s.depth / 2 - r;
                if (straight < 0)
                    throw GeometryError("The slots need a deeper area.");
                for (auto [x, y] : grid(s, s.size, s.depth, s.spacing, s.depth * 2, false)) {
                    std::vector<gp_Pnt> outline;
                    for (int end : {1, -1})
                        for (int k = 0; k <= 8; ++k) {
                            const double a = kPi_ * k / 8 + (end > 0 ? 0 : kPi_);
                            outline.emplace_back(x + r * std::cos(a),
                                                 end * straight + r * std::sin(a), 0);
                        }
                    builder.Add(all, prismOf(outline, {0, 0, h}));
                }
                break;
            }
            case TextureType::Dots:
                for (auto [x, y] : grid(s, s.size, s.size, s.spacing, s.spacing * 0.866, true))
                    builder.Add(all, BRepPrimAPI_MakeSphere(gp_Pnt(x, y, r), r).Shape());
                break;
            case TextureType::RoundHoles:
                for (auto [x, y] : grid(s, s.size, s.size, s.spacing, s.spacing * 0.866, true))
                    builder.Add(all, BRepPrimAPI_MakeCylinder(
                                         gp_Ax2(gp_Pnt(x, y, 0), gp_Dir(0, 0, 1)), r, h)
                                         .Shape());
                break;
            case TextureType::Honeycomb: { // size is across the flats
                const double corner = s.size / std::sqrt(3.0);
                for (auto [x, y] : grid(s, s.size, 2 * corner, s.spacing,
                                        s.spacing * std::sqrt(3.0) / 2, true)) {
                    std::vector<gp_Pnt> hexagon;
                    for (int k = 0; k < 6; ++k) {
                        const double a = kPi_ * (k / 3.0) + kPi_ / 6;
                        hexagon.emplace_back(x + corner * std::cos(a), y + corner * std::sin(a), 0);
                    }
                    builder.Add(all, prismOf(hexagon, {0, 0, h}));
                }
                break;
            }
            case TextureType::Diamond: break;
            }
            shape = all;
        }

        Node n;
        n.kind = ShapeKind::Imported;
        n.name = names[int(s.type)];
        n.model = makeBrepModel(shape);
        n.size = n.model->size;
        n.position = {0, 0, n.size.z / 2};
        n.color = {0.60f, 0.66f, 0.74f};
        n.hole = textureStartsAsHole(s.type);
        return n;
    } catch (const Standard_Failure&) {
        throw GeometryError("That pattern could not be built.");
    }
}

} // namespace tf
