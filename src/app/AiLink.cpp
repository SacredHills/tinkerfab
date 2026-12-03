#include "app/AiLink.h"

#include "app/MainWindow.h"
#include "app/TextShape.h"
#include "core/Clay.h"
#include "core/Import.h"
#include "core/ProjectIO.h"
#include "core/Shaping.h"
#include "core/ThreeMf.h"
#include "core/Threads.h"
#include "mcp/LinkName.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tf {

using mcp::Json;

namespace {

constexpr qint64 kMaxRequest = 4 * 1024 * 1024;

// A request that cannot be carried out, explained for the AI.
struct Refused : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void must(const Status& s)
{
    if (!s)
        throw Refused(s.message);
}

double num(const Json& a, const char* key, double fallback)
{
    const auto it = a.find(key);
    if (it == a.end() || it->is_null())
        return fallback;
    if (!it->is_number())
        throw Refused(std::string(key) + " must be a number.");
    const double v = it->get<double>();
    if (!std::isfinite(v) || std::abs(v) > 1e5)
        throw Refused(std::string(key) + " is out of range.");
    return v;
}

double need(const Json& a, const char* key)
{
    if (!a.contains(key))
        throw Refused(std::string(key) + " is required.");
    return num(a, key, 0);
}

std::string str(const Json& a, const char* key, const std::string& fallback = {})
{
    const auto it = a.find(key);
    if (it == a.end() || it->is_null())
        return fallback;
    if (!it->is_string())
        throw Refused(std::string(key) + " must be text.");
    return it->get<std::string>();
}

bool boolean(const Json& a, const char* key, bool fallback)
{
    const auto it = a.find(key);
    if (it == a.end() || it->is_null())
        return fallback;
    if (!it->is_boolean())
        throw Refused(std::string(key) + " must be true or false.");
    return it->get<bool>();
}

// Which of the allowed words was given.
int pick(const Json& a, const char* key, const std::vector<std::string>& words, int fallback)
{
    const std::string given = str(a, key);
    if (given.empty() && fallback >= 0)
        return fallback;
    for (std::size_t i = 0; i < words.size(); ++i)
        if (words[i] == given)
            return int(i);
    std::string all;
    for (const auto& w : words)
        all += (all.empty() ? "" : ", ") + w;
    throw Refused(std::string(key) + " must be one of: " + all + ".");
}

Vec3 vec(const Json& v, const char* what)
{
    if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() ||
        !v[2].is_number())
        throw Refused(std::string(what) + " must be three numbers [x, y, z].");
    const Vec3 out{v[0].get<double>(), v[1].get<double>(), v[2].get<double>()};
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(out[i]) || std::abs(out[i]) > 1e5)
            throw Refused(std::string(what) + " is out of range.");
    return out;
}

double round3(double v) { return std::round(v * 1000) / 1000; }
Json list(const Vec3& v) { return Json::array({round3(v.x), round3(v.y), round3(v.z)}); }

std::string hex(const Color& c)
{
    char out[8];
    std::snprintf(out, sizeof out, "#%02x%02x%02x", int(std::lround(c.r * 255)),
                  int(std::lround(c.g * 255)), int(std::lround(c.b * 255)));
    return out;
}

Json describe(const Node& n)
{
    const Bounds b = worldBounds(n);
    const Vec3 size = dimensions(n);
    std::string kind = kindName(n.kind);
    if (n.thread)
        kind = "thread";
    else if (n.clay)
        kind = "clay";
    else if (!n.text.empty())
        kind = "text";
    Json j{{"id", n.id},
           {"name", n.name},
           {"kind", kind},
           {"hole", n.hole},
           {"x", round3(n.position.x)},
           {"y", round3(n.position.y)},
           {"z", round3(b.min.z)},
           {"width", round3(size.x)},
           {"depth", round3(size.y)},
           {"height", round3(size.z)},
           {"rotation", list(n.rotation)},
           {"color", hex(n.color)},
           {"bounds", {{"min", list(b.min)}, {"max", list(b.max)}}}};
    if (n.locked)
        j["locked"] = true;
    if (!n.visible)
        j["visible"] = false;
    if (n.isGroup()) {
        j["parts"] = n.children.size();
        j["welded"] = !n.keepsParts();
    }
    if (!n.text.empty())
        j["text"] = n.text;
    return j;
}

// Apply the settings given in `a` to an object. Keeps its underside where it
// was unless z is given.
void applySettings(Node& n, const Json& a)
{
    const double bottom = worldBounds(n).min.z;
    if (a.contains("corner_radius"))
        n.cornerRadius = need(a, "corner_radius");
    if (a.contains("sides"))
        n.sides = int(need(a, "sides"));
    if (a.contains("wall") && n.kind == ShapeKind::Tube)
        n.wall = need(a, "wall");
    const char* const dims[] = {"width", "depth", "height"};
    for (int i = 0; i < 3; ++i)
        if (a.contains(dims[i])) {
            const double v = need(a, dims[i]);
            if (v < 0.01)
                throw Refused(std::string(dims[i]) + " must be more than 0.");
            setDimension(n, i, v);
        }
    if (a.contains("rotation"))
        n.rotation = vec(a.at("rotation"), "rotation");
    n.position.x = num(a, "x", n.position.x);
    n.position.y = num(a, "y", n.position.y);
    if (a.contains("color")) {
        const QColor c(QString::fromStdString(str(a, "color")));
        if (!c.isValid())
            throw Refused("color must look like #3388ff.");
        n.color = {float(c.redF()), float(c.greenF()), float(c.blueF())};
    }
    n.hole = boolean(a, "hole", n.hole);
    n.visible = boolean(a, "visible", n.visible);
    if (a.contains("name"))
        n.name = str(a, "name").substr(0, 100);
    validate(n);
    n.position.z += num(a, "z", bottom) - worldBounds(n).min.z;
}

std::filesystem::path toPath(const QString& s)
{
    return std::filesystem::path(s.toStdU16String());
}

// Everything one tool call needs.
struct Call {
    MainWindow& window;
    Document& doc;
    Viewport& view;
    const Json& a;
    QString folder;

    NodePtr object(const Json& id) const
    {
        if (!id.is_number_integer())
            throw Refused("An object id must be a whole number from get_scene.");
        const auto n = doc.find(id.get<NodeId>());
        if (!n)
            throw Refused("There is no object with id " + id.dump() + ". Call get_scene.");
        return n;
    }
    NodePtr object() const { return object(a.value("id", Json())); }

    NodePtr unlocked() const
    {
        const auto n = object();
        if (n->locked)
            throw Refused("That object is locked. The person can unlock it in Properties.");
        return n;
    }

    // The objects named by "ids", in scene order. None may be locked.
    Document::Ids ids() const
    {
        const Json given = a.value("ids", Json());
        if (!given.is_array() || given.empty())
            throw Refused("ids must be a list of object ids.");
        Document::Ids out;
        for (const Json& id : given) {
            const auto n = object(id);
            if (n->locked)
                throw Refused("Object " + id.dump() + " is locked.");
            out.insert(n->id);
        }
        return out;
    }

    std::vector<NodePtr> chosen(const Document::Ids& wanted) const
    {
        std::vector<NodePtr> out;
        for (const auto& n : doc.nodes())
            if (wanted.count(n->id))
                out.push_back(n);
        return out;
    }

    Json made(const std::vector<NodeId>& fresh) const
    {
        Json objects = Json::array();
        for (NodeId id : fresh)
            if (const auto n = doc.find(id))
                objects.push_back(describe(*n));
        view.setSelection({fresh.begin(), fresh.end()});
        return mcp::textResult(Json{{"objects", objects}}.dump());
    }

    Json add(Node n) const
    {
        applySettings(n, a);
        return made({doc.add(std::move(n))});
    }

    Json edit(NodeId id, const std::function<void(Node&)>& change) const
    {
        must(doc.edit({id}, change));
        return made({id});
    }

    Json scene() const
    {
        Json objects = Json::array();
        for (const auto& n : doc.nodes())
            objects.push_back(describe(*n));
        return mcp::textResult(Json{{"objects", objects},
                                    {"selected", view.selection()},
                                    {"lengths_are_in", "mm"},
                                    {"person_sees_units", unitSuffix(doc.units)}}
                                   .dump());
    }

    Json screenshot() const
    {
        if (!view.renderingAvailable())
            throw Refused("The 3D view is not available on this computer.");
        const int which = pick(a, "view",
                               {"current", "home", "top", "bottom", "front", "back", "left",
                                "right"},
                               1);
        const CameraState before = view.camera();
        const auto selection = view.selection();
        if (which > 0) {
            view.setSelection({}); // no handles in the picture
            view.setView(StandardView(which - 1));
            view.frame(false);
        }
        QImage image = view.grabFramebuffer();
        if (which > 0) {
            view.setCamera(before);
            view.setSelection(selection);
        }
        if (image.isNull())
            throw Refused("The picture could not be taken.");
        if (image.width() > 1000)
            image = image.scaledToWidth(1000, Qt::SmoothTransformation);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.convertToFormat(QImage::Format_RGB32).save(&buffer, "PNG");
        return {{"content", Json::array({{{"type", "image"},
                                          {"data", png.toBase64().toStdString()},
                                          {"mimeType", "image/png"}}})},
                {"isError", false}};
    }

    Json addShape() const
    {
        const char* const shapes[] = {"cube", "box", "sphere", "cylinder", "cone", "torus",
                                      "wedge", "pyramid", "roof", "tube", "roundedbox",
                                      "polygon"};
        const int i = pick(a, "shape", {std::begin(shapes), std::end(shapes)}, -1);
        return add(makeShape(shapes[i]));
    }

    Json addText() const
    {
        Node n = makeTextNode(QString::fromStdString(str(a, "text")),
                              QString::fromStdString(str(a, "font", "Arial")),
                              boolean(a, "bold", false));
        if (a.contains("letter_height"))
            setLetterSize(n, need(a, "letter_height"));
        if (a.contains("thickness"))
            setDimension(n, 2, std::max(0.05, need(a, "thickness")));
        n.position.z = n.size.z / 2;
        return add(std::move(n));
    }

    Json addThread() const
    {
        ThreadSpec s;
        s.type = ThreadSpec::Type(pick(a, "type", {"screw", "nut", "hole"}, -1));
        s.head = ThreadSpec::Head(pick(a, "head", {"none", "hex", "socket", "countersunk"}, 1));
        double flats = 0;
        const std::string size = str(a, "size", a.contains("diameter") ? "" : "M6");
        if (!size.empty()) {
            const auto& all = threadPresets();
            const auto it = std::find_if(all.begin(), all.end(),
                                         [&](const ThreadPreset& p) { return size == p.name; });
            if (it == all.end()) {
                std::string names;
                for (const auto& p : all)
                    names += std::string(names.empty() ? "" : ", ") + p.name;
                throw Refused("Unknown size. Use one of " + names + ", or give diameter and pitch.");
            }
            s.diameter = it->diameter;
            s.pitch = it->pitch;
            flats = it->flats;
        }
        s.diameter = num(a, "diameter", s.diameter);
        s.pitch = num(a, "pitch", s.pitch);
        standardHead(s, flats > 0 ? flats : s.diameter * 1.7);
        s.length = num(a, "length", s.type == ThreadSpec::Type::Nut ? s.length : 20);
        s.gap = num(a, "gap", s.gap);
        s.leftHand = boolean(a, "left_hand", false);
        Node n = makeThreadNode(s);
        if (s.type == ThreadSpec::Type::Hole)
            n.hole = true;
        return add(std::move(n));
    }

    Json addSketch() const
    {
        const Json points = a.value("points", Json());
        if (!points.is_array() || points.size() < 3 || points.size() > 2000)
            throw Refused("points must be a list of 3 to 2000 [x, y] pairs.");
        const bool spin = pick(a, "mode", {"extrude", "spin"}, 0) == 1;
        std::vector<std::array<double, 2>> corners;
        for (const Json& p : points) {
            if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number())
                throw Refused("Every point must be [x, y].");
            corners.push_back({p[0].get<double>(), p[1].get<double>()});
            if (!(std::abs(corners.back()[0]) <= 1e5 && std::abs(corners.back()[1]) <= 1e5))
                throw Refused("A point is out of range.");
            if (spin && corners.back()[0] < 0)
                throw Refused("For spin, the first number of each point cannot be negative.");
        }
        Outline outline{corners.front()};
        for (std::size_t i = 0; i < corners.size(); ++i) {
            const auto p = corners[i], q = corners[(i + 1) % corners.size()];
            for (double t : {1.0 / 3, 2.0 / 3})
                outline.push_back({p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t});
            outline.push_back(q);
        }
        Node n;
        n.kind = ShapeKind::Imported;
        n.name = spin ? "Spun shape" : "Sketch";
        n.color = {0.30f, 0.65f, 0.55f};
        const double height = num(a, "height", 10);
        if (!spin && height < 0.05)
            throw Refused("height must be at least 0.05 mm.");
        n.model = spin ? makeRevolvedModel({outline}, num(a, "degrees", 360))
                       : makeExtrudedModel({{outline}}, height, true);
        n.size = n.model->size;
        n.position = {0, 0, n.size.z / 2};
        // "height" meant the pull, not a resize.
        Json settings = a;
        settings.erase("height");
        applySettings(n, settings);
        return made({doc.add(std::move(n))});
    }

    Json update() const
    {
        const auto n = unlocked();
        return edit(n->id, [&](Node& copy) {
            // Words and screws are not stretched here: say so instead.
            if (copy.thread &&
                (a.contains("width") || a.contains("depth") || a.contains("height")))
                throw GeometryError("A screw or nut cannot be stretched. Delete it and add one "
                                    "with the size you want.");
            applySettings(copy, a);
        });
    }

    Json remove() const
    {
        const auto which = ids();
        must(doc.remove(which));
        view.pruneSelection();
        return mcp::textResult("Deleted " + std::to_string(which.size()) + " object(s).");
    }

    Json duplicate() const
    {
        return made(doc.duplicate(ids(), {num(a, "dx", 10), num(a, "dy", 10), num(a, "dz", 0)}));
    }

    Json group() const
    {
        const GroupOp ops[] = {GroupOp::Combine, GroupOp::Intersect, GroupOp::Keep};
        GroupOp op = ops[pick(a, "operation", {"combine", "intersect", "keep"}, 0)];
        const auto which = ids();
        if (op == GroupOp::Combine && doc.mustKeepParts(which))
            op = GroupOp::Keep;
        NodeId id = 0;
        must(doc.group(which, op, &id));
        return made({id});
    }

    Json ungroup() const
    {
        std::vector<NodeId> released;
        must(doc.ungroup(unlocked()->id, &released));
        return made(released);
    }

    int axis() const { return pick(a, "axis", {"x", "y", "z"}, -1); }

    Json align() const
    {
        const auto which = ids();
        must(doc.align(which, axis(), AlignMode(pick(a, "to", {"min", "center", "max"}, -1))));
        return made({which.begin(), which.end()});
    }

    Json mirror() const
    {
        const auto which = ids();
        must(doc.mirror(which, axis()));
        return made({which.begin(), which.end()});
    }

    Json split() const
    {
        const auto which = ids();
        std::vector<NodeId> upper;
        must(doc.split(which, axis(), need(a, "at"), &upper));
        view.pruneSelection();
        return scene();
    }

    Json pattern() const
    {
        PatternSpec s;
        s.circle = pick(a, "type", {"grid", "circle"}, -1) == 1;
        auto count = [&](const char* key, int fallback) {
            const double v = num(a, key, fallback);
            if (v < 1 || v > 200)
                throw Refused(std::string(key) + " must be 1 to 200.");
            return int(v);
        };
        s.countX = count("count_x", 1);
        s.countY = count("count_y", 1);
        s.count = count("count", s.count);
        s.stepX = num(a, "step_x", s.stepX);
        s.stepY = num(a, "step_y", s.stepY);
        s.radius = num(a, "radius", s.radius);
        s.angle = num(a, "angle", s.angle);
        s.turn = boolean(a, "turn", true);
        const int total = s.circle ? s.count : s.countX * s.countY;
        const auto which = ids();
        if (total * int(which.size()) > 500)
            throw Refused("That would make more than 500 objects.");
        Document::Nodes copies;
        for (Node& copy : patternCopies(chosen(which), s))
            copies.push_back(std::make_shared<Node>(std::move(copy)));
        if (copies.empty())
            throw Refused("That pattern makes no copies.");
        return made(doc.paste(copies, {}));
    }

    Json edges() const
    {
        const auto n = object();
        Json out = Json::array();
        for (const EdgeLine& e : sharpEdges(*n)) {
            double length = 0;
            for (std::size_t i = 1; i < e.points.size(); ++i)
                length += tf::length(e.points[i] - e.points[i - 1]);
            out.push_back({{"edge", e.index},
                           {"from", list(e.points.front())},
                           {"middle", list(e.points[e.points.size() / 2])},
                           {"to", list(e.points.back())},
                           {"length", round3(length)}});
        }
        return mcp::textResult(Json{{"edges", out}}.dump());
    }

    Json finishThem() const
    {
        const auto n = unlocked();
        std::vector<int> which;
        if (a.contains("edges")) {
            for (const Json& e : a.at("edges")) {
                if (!e.is_number_integer())
                    throw Refused("edges must be whole numbers from list_edges.");
                which.push_back(e.get<int>());
            }
        } else {
            for (const EdgeLine& e : sharpEdges(*n))
                which.push_back(e.index);
        }
        const double size = need(a, "size");
        const bool bevel = pick(a, "style", {"round", "bevel"}, 0) == 1;
        return edit(n->id, [&](Node& copy) { copy = finishEdges(copy, which, size, bevel); });
    }

    Json hollow() const
    {
        const auto n = unlocked();
        const double wall = need(a, "wall");
        const auto side = OpenSide(pick(
            a, "open_side", {"none", "top", "bottom", "front", "back", "left", "right"}, 1));
        return edit(n->id, [&](Node& copy) { copy = hollowed(copy, wall, side); });
    }

    Json blend() const
    {
        const auto which = ids();
        const auto objects = chosen(which);
        const int cells[] = {40, 64, 96, 150};
        const double softness = num(a, "softness", 3);
        Node clay = makeClayNode(blendClay(
            objects, std::max(0.0, softness), cells[pick(a, "detail", {"low", "medium", "high", "very_high"}, 1)]));
        for (const auto& n : objects)
            if (!n->hole) {
                clay.color = n->color;
                break;
            }
        NodeId id = 0;
        must(doc.replace(which, std::move(clay), &id));
        return made({id});
    }

    Json sculpt() const
    {
        const auto n = unlocked();
        if (!n->clay)
            throw Refused("Only clay can be sculpted. Use blend_clay first.");
        const Json strokes = a.value("strokes", Json());
        if (!strokes.is_array() || strokes.empty() || strokes.size() > 100)
            throw Refused("strokes must be a list of 1 to 100 strokes.");
        ClaySculpt clay(clayOf(*n));
        if (boolean(a, "mirror", true))
            clay.setMirror(n->position.x);
        clay.setAddDetail(boolean(a, "add_detail", true));
        int touches = 0;
        for (const Json& s : strokes) {
            if (!s.is_object())
                throw Refused("Every stroke must be an object.");
            const auto brush = Brush(pick(s, "brush",
                                          {"pull", "push", "puff", "smooth", "flatten", "grab",
                                           "crease", "pinch", "ridge"},
                                          -1));
            const Vec3 wanted = vec(s.value("point", Json()), "point");
            const double radius = need(s, "radius");
            if (radius < 0.1)
                throw Refused("radius must be at least 0.1 mm.");
            const Vec3 at = clay.nearest(wanted);
            if (brush == Brush::Grab) {
                clay.beginGrab(at, radius);
                clay.grab(vec(s.value("to", Json()), "to") - at);
                clay.endGrab();
                continue;
            }
            const double strength = std::clamp(num(s, "strength", 0.5), 0.0, 1.0);
            const int repeat = std::clamp(int(num(s, "repeat", 1)), 1, 30);
            // With "to", the brush is drawn along a line over the surface.
            const bool line = s.contains("to");
            const Vec3 end = line ? vec(s.at("to"), "to") : wanted;
            const double far = length(end - wanted);
            const int steps = line ? int(std::min(std::ceil(far / (radius * 0.25)), 200.0)) : 0;
            touches += (steps + 1) * repeat;
            if (touches > 3000)
                throw Refused("That is too much brushing for one call. Split it up.");
            for (int k = 0; k <= steps; ++k) {
                const double t = steps ? double(k) / steps : 0;
                const Vec3 spot = k ? clay.nearest(wanted + (end - wanted) * t) : at;
                for (int i = 0; i < repeat; ++i)
                    clay.dab(brush, spot, radius, strength);
            }
        }
        return edit(n->id, [&](Node& copy) { setClay(copy, clay.mesh()); });
    }

    Json history(bool back) const
    {
        const int steps = std::clamp(int(num(a, "steps", 1)), 1, 100);
        int done = 0;
        while (done < steps && (back ? doc.canUndo() : doc.canRedo())) {
            back ? doc.undo() : doc.redo();
            ++done;
        }
        view.pruneSelection();
        if (!done)
            throw Refused(back ? "There is nothing to undo." : "There is nothing to redo.");
        return scene();
    }

    // A new file in the output folder: never a path of the AI's choosing, and
    // never over something already there.
    QString freshFile(const QString& extension, const QString& alsoFree = {}) const
    {
        QString name = QString::fromStdString(str(a, "file_name"));
        name.remove(QRegularExpression("[^\\p{L}\\p{N} _-]"));
        name = name.simplified().left(60);
        if (name.isEmpty())
            throw Refused("file_name needs some letters or numbers.");
        static const QRegularExpression reserved("^(con|prn|aux|nul|com\\d|lpt\\d)$",
                                                 QRegularExpression::CaseInsensitiveOption);
        if (reserved.match(name).hasMatch())
            name += " model";
        const QDir dir(folder);
        if (!dir.mkpath("."))
            throw Refused("The folder for AI files could not be made.");
        for (int i = 1; i < 1000; ++i) {
            const QString stem = i == 1 ? name : QString("%1 %2").arg(name).arg(i);
            if (!dir.exists(stem + extension) &&
                (alsoFree.isEmpty() || !dir.exists(stem + alsoFree)))
                return dir.filePath(stem + extension);
        }
        throw Refused("Too many files with that name.");
    }

    Json exportModel() const
    {
        const std::vector<std::string> formats{"stl", "3mf", "obj", "step"};
        const int f = pick(a, "format", formats, -1);
        const QString file = freshFile("." + QString::fromStdString(formats[f]),
                                       f == 2 ? ".mtl" : "");
        if (doc.nodes().empty())
            throw Refused("There is nothing to export.");
        if (f == 0)
            exportStl(doc.nodes(), toPath(file), false);
        else if (f == 1)
            export3mf(doc.nodes(), toPath(file));
        else if (f == 2)
            exportObj(doc.nodes(), toPath(file));
        else
            exportStep(doc.nodes(), toPath(file));
        view.showMessage("AI exported " + QDir::toNativeSeparators(file));
        return mcp::textResult("Saved " + QDir::toNativeSeparators(file).toStdString());
    }

    Json saveCopy() const
    {
        const QString file = freshFile(".cadproj");
        must(saveProject(doc, view.camera(), toPath(file)));
        view.showMessage("AI saved a copy: " + QDir::toNativeSeparators(file));
        return mcp::textResult("Saved " + QDir::toNativeSeparators(file).toStdString());
    }

    Json run(const std::string& tool) const
    {
        if (tool == "get_scene") return scene();
        if (tool == "screenshot") return screenshot();
        if (tool == "add_shape") return addShape();
        if (tool == "add_text") return addText();
        if (tool == "add_thread") return addThread();
        if (tool == "add_sketch") return addSketch();
        if (tool == "update_object") return update();
        if (tool == "delete_objects") return remove();
        if (tool == "duplicate_objects") return duplicate();
        if (tool == "group_objects") return group();
        if (tool == "ungroup_object") return ungroup();
        if (tool == "align_objects") return align();
        if (tool == "mirror_objects") return mirror();
        if (tool == "split_objects") return split();
        if (tool == "pattern_objects") return pattern();
        if (tool == "list_edges") return edges();
        if (tool == "finish_edges") return finishThem();
        if (tool == "hollow_object") return hollow();
        if (tool == "blend_clay") return blend();
        if (tool == "sculpt") return sculpt();
        if (tool == "undo") return history(true);
        if (tool == "redo") return history(false);
        if (tool == "export_model") return exportModel();
        if (tool == "save_project") return saveCopy();
        throw Refused("Unknown tool.");
    }
};

} // namespace

AiLink::AiLink(MainWindow& window) : QObject(&window), window_(window) {}

bool AiLink::listening() const { return server_ && server_->isListening(); }

bool AiLink::setListening(bool on, QString* problem)
{
    if (!on) {
        if (server_) {
            server_->close();
            // Drop whoever is connected too.
            for (QLocalSocket* s : server_->findChildren<QLocalSocket*>())
                s->abort();
            server_->deleteLater();
            server_ = nullptr;
        }
        return true;
    }
    if (listening())
        return true;
    const QString name = mcp::linkName();
    QLocalSocket other;
    other.connectToServer(name);
    if (other.waitForConnected(300)) {
        if (problem)
            *problem = "Another TinkerFab window already has the AI connection.";
        return false;
    }
    QLocalServer::removeServer(name); // left behind by a crash
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, &AiLink::accept);
    if (!server_->listen(name)) {
        if (problem)
            *problem = "The AI connection could not start: " + server_->errorString();
        delete server_;
        server_ = nullptr;
        return false;
    }
    return true;
}

void AiLink::accept()
{
    while (server_ && server_->hasPendingConnections()) {
        QLocalSocket* socket = server_->nextPendingConnection();
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void AiLink::read(QLocalSocket* socket)
{
    while (socket->canReadLine()) {
        const QByteArray line = socket->readLine(kMaxRequest);
        const Json request = Json::parse(line.constData(), nullptr, false);
        if (request.is_discarded() || !request.is_object() ||
            !request.value("tool", Json()).is_string())
            return socket->abort();
        const std::string reply = run(request.at("tool").get<std::string>(),
                                      request.value("arguments", Json::object()))
                                      .dump(-1, ' ', false, Json::error_handler_t::replace) +
                                  "\n";
        socket->write(reply.data(), qint64(reply.size()));
        socket->flush();
    }
    if (socket->bytesAvailable() > kMaxRequest)
        socket->abort();
}

Json AiLink::run(const std::string& tool, const Json& arguments)
{
    Document& doc = window_.document();
    Viewport& view = window_.viewport();
    // Never reach in while the person is in the middle of something.
    if (busy_ || doc.inInteraction() || QApplication::activeModalWidget() ||
        QApplication::mouseButtons() != Qt::NoButton || view.dimensionEditor())
        return mcp::textResult(
            QApplication::activeModalWidget()
                ? "A window is open in TinkerFab. Ask the person to close it, then try again."
                : "The person is in the middle of something in TinkerFab. Wait a moment and "
                  "try again.",
            true);
    busy_ = true;
    QString folder = outputFolder;
    if (folder.isEmpty())
        folder = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
                     .filePath("TinkerFab AI");
    Json result;
    try {
        view.stopEdgePicking();
        if (!arguments.is_object())
            throw Refused("The arguments must be an object.");
        result = Call{window_, doc, view, arguments, folder}.run(tool);
        const bool looks = tool == "get_scene" || tool == "screenshot" || tool == "list_edges";
        if (!looks && tool != "export_model" && tool != "save_project")
            view.showMessage("AI: " + QString::fromStdString(tool).replace('_', ' '));
    } catch (const Refused& e) {
        result = mcp::textResult(e.what(), true);
    } catch (const GeometryError& e) {
        result = mcp::textResult(e.what(), true);
    } catch (const std::exception&) {
        result = mcp::textResult("That could not be done with this shape.", true);
    } catch (...) { // the geometry kernel throws its own types
        result = mcp::textResult("The geometry kernel could not complete that operation.", true);
    }
    busy_ = false;
    return result;
}

} // namespace tf
