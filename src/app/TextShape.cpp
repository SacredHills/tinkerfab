#include "app/TextShape.h"

#include "core/Import.h"

#include <QFont>
#include <QFontInfo>
#include <QGlyphRun>
#include <QPainterPath>
#include <QRawFont>
#include <QTextLayout>

#include <cmath>

namespace tf {

namespace {

constexpr double kCapHeightMm = 20;
constexpr double kThicknessMm = 5;

std::vector<Outline> outlines(const QPainterPath& path, double scale)
{
    std::vector<Outline> out;
    auto point = [&](const QPointF& p) { // font Y points down
        return std::array<double, 2>{p.x() * scale, -p.y() * scale};
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        if (e.isMoveTo() || out.empty()) {
            out.push_back({point(e)});
        } else if (e.isLineTo()) {
            const auto a = out.back().back(), b = point(e);
            for (int k = 1; k <= 3; ++k)
                out.back().push_back(
                    {a[0] + (b[0] - a[0]) * k / 3, a[1] + (b[1] - a[1]) * k / 3});
        } else if (e.isCurveTo() && i + 2 < path.elementCount()) {
            out.back().push_back(point(e));
            out.back().push_back(point(path.elementAt(++i)));
            out.back().push_back(point(path.elementAt(++i)));
        }
    }
    return out;
}

} // namespace

void setText(Node& node, const QString& text, const QString& family, bool bold)
{
    const QString words = text.trimmed();
    if (words.isEmpty() || words.size() > kMaxTextLength)
        throw GeometryError("Type between 1 and 100 characters.");

    QFont font(family);
    font.setPixelSize(200); // outlines are scaled afterwards
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferNoHinting);

    QTextLayout capital("H", font);
    capital.beginLayout();
    capital.createLine();
    capital.endLayout();
    double capHeight = 0;
    for (const QGlyphRun& run : capital.glyphRuns())
        for (quint32 glyph : run.glyphIndexes())
            capHeight = std::max(capHeight, run.rawFont().pathForGlyph(glyph).boundingRect().height());
    if (capHeight <= 0)
        capHeight = 140;

    QTextLayout layout(words, font);
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();
    std::vector<std::vector<Outline>> letters;
    for (const QGlyphRun& run : layout.glyphRuns()) {
        const auto glyphs = run.glyphIndexes();
        const auto positions = run.positions();
        for (qsizetype i = 0; i < glyphs.size(); ++i) {
            const QPainterPath path =
                run.rawFont().pathForGlyph(glyphs[i]).translated(positions[i]);
            if (!path.isEmpty())
                letters.push_back(outlines(path, kCapHeightMm / capHeight));
        }
    }
    if (letters.empty())
        throw GeometryError("This font has no shapes for that text.");

    auto model = makeExtrudedModel(letters, kThicknessMm);
    // Keep any stretch the person gave the previous lettering.
    Vec3 stretch{1, 1, 1};
    double thickness = kThicknessMm;
    if (node.model) {
        stretch = {node.size.x / node.model->size.x, node.size.y / node.model->size.y, 1};
        thickness = node.size.z;
    }
    node.kind = ShapeKind::Imported;
    node.size = {model->size.x * stretch.x, model->size.y * stretch.y, thickness};
    node.model = std::move(model);
    node.text = words.toStdString();
    node.font = QFontInfo(font).family().toStdString();
    node.bold = bold;
}

Node makeTextNode(const QString& text, const QString& family, bool bold)
{
    Node n;
    n.name = "Text";
    n.color = {0.30f, 0.62f, 0.88f};
    setText(n, text, family, bold);
    n.position = {0, 0, n.size.z / 2};
    return n;
}

double letterSize(const Node& node)
{
    return node.model ? kCapHeightMm * node.size.y / node.model->size.y : 0;
}

void setLetterSize(Node& node, double mm)
{
    if (!node.model || !std::isfinite(mm) || mm < 1 || mm > 5000)
        throw GeometryError("Letter size must be between 1 mm and 5 000 mm.");
    const double factor = mm / letterSize(node);
    node.size.x *= factor;
    node.size.y *= factor;
}

Node libraryShape(const QString& libraryId)
{
    if (libraryId != "text")
        return makeShape(libraryId.toStdString());
    // Built once: dragging asks for it on every mouse move.
    static const Node text = makeTextNode("TEXT", "Arial", true);
    return text;
}

} // namespace tf
