#include "app/Icons.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace tf {

QIcon toolIcon(const QString& name)
{
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2); // drawn on a 24x24 grid
    const QColor ink(214, 222, 232), accent(76, 160, 240);
    p.setPen(QPen(ink, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

    auto line = [&](double x1, double y1, double x2, double y2) {
        p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };
    auto path = [&](std::initializer_list<QPointF> points) {
        p.drawPolyline(points.begin(), int(points.size()));
    };

    if (name == "new") {
        path({{6, 3}, {14, 3}, {19, 8}, {19, 21}, {6, 21}, {6, 3}});
        path({{14, 3}, {14, 8}, {19, 8}});
    } else if (name == "open") {
        path({{3, 19}, {3, 5}, {9, 5}, {11, 8}, {19, 8}, {19, 11}});
        path({{3, 19}, {7, 11}, {22, 11}, {18, 19}, {3, 19}});
    } else if (name == "save") {
        path({{4, 4}, {17, 4}, {20, 7}, {20, 20}, {4, 20}, {4, 4}});
        p.drawRect(QRectF(8, 13, 8, 7));
        p.drawRect(QRectF(8, 4, 7, 5));
    } else if (name == "undo" || name == "redo") {
        if (name == "redo") {
            p.translate(24, 0);
            p.scale(-1, 1);
        }
        path({{9, 4}, {4, 9}, {9, 14}});
        QPainterPath curve(QPointF(4, 9));
        curve.lineTo(14, 9);
        curve.cubicTo(22, 9, 22, 20, 13, 20);
        p.drawPath(curve);
    } else if (name == "copy" || name == "duplicate") {
        p.drawRect(QRectF(8, 8, 12, 12));
        path({{16, 4}, {4, 4}, {4, 16}});
        if (name == "duplicate") {
            line(14, 11, 14, 17);
            line(11, 14, 17, 14);
        }
    } else if (name == "paste") {
        path({{9, 5}, {5, 5}, {5, 21}, {19, 21}, {19, 5}, {15, 5}});
        p.drawRect(QRectF(9, 3, 6, 4));
    } else if (name == "delete") {
        line(4, 7, 20, 7);
        path({{6, 7}, {7, 21}, {17, 21}, {18, 7}});
        path({{9, 7}, {9, 3}, {15, 3}, {15, 7}});
    } else if (name == "group") {
        p.setBrush(QColor(32, 132, 255, 90));
        QPainterPath a, b;
        a.addRect(3, 3, 12, 12);
        b.addEllipse(8, 8, 13, 13);
        p.drawPath(a.united(b));
    } else if (name == "groupKeep") {
        p.setBrush(QColor(32, 132, 255, 90));
        p.drawRect(QRectF(5, 5, 8, 8));
        p.setBrush(QColor(255, 160, 60, 150));
        p.drawEllipse(QRectF(11, 11, 9, 9));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ink, 1.3, Qt::DashLine));
        p.drawRect(QRectF(2, 2, 20, 20));
    } else if (name == "ungroup") {
        p.drawRect(QRectF(3, 3, 9, 9));
        p.drawEllipse(QRectF(12, 12, 9, 9));
    } else if (name == "align") {
        line(4, 3, 4, 21);
        p.setBrush(accent);
        p.drawRect(QRectF(7, 5, 13, 5));
        p.drawRect(QRectF(7, 14, 8, 5));
    } else if (name == "mirror") {
        p.setPen(QPen(ink, 1.5, Qt::DashLine));
        line(12, 3, 12, 21);
        p.setPen(QPen(ink, 1.7));
        path({{9, 6}, {9, 18}, {3, 18}, {9, 6}});
        p.setBrush(accent);
        path({{15, 6}, {15, 18}, {21, 18}, {15, 6}});
    } else if (name == "export") {
        path({{4, 14}, {4, 20}, {20, 20}, {20, 14}});
        line(12, 16, 12, 4);
        path({{7, 9}, {12, 4}, {17, 9}});
    } else if (name == "import") {
        path({{4, 14}, {4, 20}, {20, 20}, {20, 14}});
        line(12, 4, 12, 16);
        path({{7, 11}, {12, 16}, {17, 11}});
    } else if (name == "measure") {
        path({{3, 16}, {16, 3}, {21, 8}, {8, 21}, {3, 16}});
        line(7, 12, 10, 15);
        line(10, 9, 12, 11);
        line(13, 6, 16, 9);
    } else if (name == "split") {
        p.drawRect(QRectF(3, 6, 7, 12));
        p.drawRect(QRectF(14, 6, 7, 12));
        QPen dashed = p.pen();
        dashed.setStyle(Qt::DashLine);
        p.setPen(dashed);
        line(12, 2, 12, 22);
    } else if (name == "view") {
        path({{12, 3}, {20, 7.5}, {20, 16.5}, {12, 21}, {4, 16.5}, {4, 7.5}, {12, 3}});
        path({{4, 7.5}, {12, 12}, {20, 7.5}});
        line(12, 12, 12, 21);
    } else if (name == "lock") {
        p.drawRect(QRectF(5, 11, 14, 10));
        p.drawArc(QRectF(8, 4, 8, 12), 0, 180 * 16);
    }
    return QIcon(pixmap);
}

QPixmap shapeThumbnail(const Node& node, int size)
{
    const Mesh& mesh = localMesh(node);
    const Vec3 toEye = normalized({-0.5, -0.75, 0.55});
    const Vec3 right = normalized(cross(toEye * -1.0, {0, 0, 1}));
    const Vec3 up = cross(right, toEye * -1.0);

    struct Triangle {
        double depth, light;
        QPolygonF points;
    };
    std::vector<Triangle> triangles;
    const double scale = size * 0.82 / std::max({node.size.x, node.size.y, node.size.z}) * 0.78;
    for (size_t i = 0; i + 8 < mesh.positions.size(); i += 9) {
        Vec3 v[3];
        for (int k = 0; k < 3; ++k)
            v[k] = {mesh.positions[i + 3 * k], mesh.positions[i + 3 * k + 1],
                    mesh.positions[i + 3 * k + 2]};
        const Vec3 normal = normalized(cross(v[1] - v[0], v[2] - v[0]));
        if (dot(normal, toEye) <= 0)
            continue;
        Triangle t;
        t.depth = dot(v[0] + v[1] + v[2], toEye);
        t.light = 0.55 + 0.5 * std::max(0.0, dot(normal, normalized({-0.4, -0.5, 0.8})));
        for (const Vec3& q : v)
            t.points << QPointF(size / 2.0 + dot(q, right) * scale,
                                size / 2.0 - dot(q, up) * scale);
        triangles.push_back(std::move(t));
    }
    std::sort(triangles.begin(), triangles.end(),
              [](const Triangle& a, const Triangle& b) { return a.depth < b.depth; });

    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    for (const Triangle& t : triangles) {
        auto shade = [&](float c) { return float(std::min(1.0, c * t.light)); };
        const QColor color =
            QColor::fromRgbF(shade(node.color.r), shade(node.color.g), shade(node.color.b));
        p.setPen(QPen(color, 0.7)); // closes hairline gaps between triangles
        p.setBrush(color);
        p.drawPolygon(t.points);
    }
    return pixmap;
}

} // namespace tf
