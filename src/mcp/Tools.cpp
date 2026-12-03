#include "mcp/McpProtocol.h"

namespace tf::mcp {

namespace {

Json number(const char* about = "") { return {{"type", "number"}, {"description", about}}; }
Json integer(const char* about = "") { return {{"type", "integer"}, {"description", about}}; }
Json flag(const char* about = "") { return {{"type", "boolean"}, {"description", about}}; }
Json text(const char* about = "") { return {{"type", "string"}, {"description", about}}; }
Json choice(Json values, const char* about = "")
{
    return {{"type", "string"}, {"enum", std::move(values)}, {"description", about}};
}
Json ids(const char* about = "Object ids from get_scene")
{
    return {{"type", "array"}, {"items", {{"type", "integer"}}}, {"minItems", 1},
            {"description", about}};
}
Json point(const char* about)
{
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3},
            {"description", about}};
}

enum class Kind { Read, Change, Remove };

Json tool(const char* name, const char* description, Json properties, Json required = Json::array(),
          Kind kind = Kind::Change)
{
    if (properties.is_null())
        properties = Json::object();
    return {{"name", name},
            {"description", description},
            {"inputSchema",
             {{"type", "object"}, {"properties", properties}, {"required", required}}},
            {"annotations",
             {{"readOnlyHint", kind == Kind::Read},
              {"destructiveHint", kind == Kind::Remove},
              {"openWorldHint", false}}}};
}

// Settings an object can be created with or changed to.
Json placed(Json more = Json::object())
{
    Json p{{"x", number("Centre, mm")},
           {"y", number("Centre, mm")},
           {"z", number("Height of the underside, mm (0 = on the ground)")},
           {"rotation", point("Degrees about X, Y, Z")},
           {"color", text("#rrggbb")},
           {"hole", flag("Cuts away material when grouped")},
           {"name", text()}};
    p.update(more);
    return p;
}

Json sizes(Json more = Json::object())
{
    Json p = placed({{"width", number("Size along X, mm")},
                     {"depth", number("Size along Y, mm")},
                     {"height", number("Size along Z, mm")},
                     {"corner_radius", number("Rounded boxes, mm")},
                     {"sides", integer("Polygons and pyramids")},
                     {"wall", number("Tube wall, mm")}});
    p.update(more);
    return p;
}

Json build()
{
    const Json axis = choice({"x", "y", "z"});
    return Json::array({
        tool("get_scene", "List every object with its id, kind, size and place, plus the "
             "selection and the person's display units.", {}, Json::array(), Kind::Read),
        tool("screenshot", "A picture of the 3D view.",
             {{"view", choice({"current", "home", "top", "bottom", "front", "back", "left",
                               "right"}, "Default home. 'current' is exactly what the person sees")}},
             Json::array(), Kind::Read),
        tool("add_shape", "Add a basic shape.",
             sizes({{"shape", choice({"cube", "box", "sphere", "cylinder", "cone", "torus",
                                      "wedge", "pyramid", "roof", "tube", "roundedbox",
                                      "polygon"})}}),
             {"shape"}),
        tool("add_text", "Add solid 3D lettering.",
             placed({{"text", text()},
                     {"letter_height", number("Height of a capital letter, mm")},
                     {"thickness", number("mm")},
                     {"font", text("Font family, default Arial")},
                     {"bold", flag()}}),
             {"text"}),
        tool("add_thread", "Add a screw, nut or threaded hole with a real 60-degree thread.",
             placed({{"type", choice({"screw", "nut", "hole"})},
                     {"size", text("Standard size such as M3, M6, M8, #6-32 or 1/4-20")},
                     {"diameter", number("mm, instead of a standard size")},
                     {"pitch", number("mm between turns")},
                     {"length", number("Thread length, or nut thickness, mm")},
                     {"head", choice({"none", "hex", "socket", "countersunk"}, "Screws only")},
                     {"gap", number("Printing clearance for nuts and holes, mm")},
                     {"left_hand", flag()}}),
             {"type"}),
        tool("add_sketch", "Draw a flat outline from points, then pull it up into a solid "
             "(extrude) or spin it around the upright axis (spin).",
             placed({{"points",
                      {{"type", "array"}, {"minItems", 3},
                       {"items", {{"type", "array"}, {"items", {{"type", "number"}}},
                                  {"minItems", 2}, {"maxItems", 2}}},
                       {"description", "Corners in order, mm. extrude: [x, y] on the ground. "
                                       "spin: [distance from the axis (0 or more), height]"}}},
                     {"mode", choice({"extrude", "spin"})},
                     {"height", number("extrude: how far to pull up, mm")},
                     {"degrees", number("spin: how far round, default 360")}}),
             {"points"}),
        tool("update_object", "Move, resize, turn, recolour or rename one object. Only what "
             "you give changes.",
             sizes({{"id", integer()}, {"visible", flag()}}), {"id"}),
        tool("delete_objects", "Delete objects.", {{"ids", ids()}}, {"ids"}, Kind::Remove),
        tool("duplicate_objects", "Copy objects, offset from the originals.",
             {{"ids", ids()}, {"dx", number()}, {"dy", number()}, {"dz", number()}}, {"ids"}),
        tool("group_objects", "Make several objects one. combine: weld the solids into one color "
             "and cut away the holes. intersect: keep only the overlap. keep: only hold them "
             "together, each part keeping its color and detail (use for characters and "
             "multi-color models; combine falls back to this for very detailed meshes with no "
             "holes).",
             {{"ids", ids()}, {"operation", choice({"combine", "intersect", "keep"})}}, {"ids"}),
        tool("ungroup_object", "Take a group apart.", {{"id", integer()}}, {"id"}),
        tool("align_objects", "Line objects up along an axis.",
             {{"ids", ids()}, {"axis", axis}, {"to", choice({"min", "center", "max"})}},
             {"ids", "axis", "to"}),
        tool("mirror_objects", "Flip objects along an axis.", {{"ids", ids()}, {"axis", axis}},
             {"ids", "axis"}),
        tool("split_objects", "Cut objects with a flat plane at a coordinate.",
             {{"ids", ids()}, {"axis", axis}, {"at", number("mm along that axis")}},
             {"ids", "axis", "at"}),
        tool("pattern_objects", "Repeat objects in a grid or around a circle.",
             {{"ids", ids()},
              {"type", choice({"grid", "circle"})},
              {"count_x", integer()}, {"count_y", integer()},
              {"step_x", number("Centre to centre, mm")}, {"step_y", number()},
              {"count", integer("circle: total including the original")},
              {"radius", number("circle: its centre is this far to the left (-X)")},
              {"angle", number("circle: degrees covered, default 360")},
              {"turn", flag("circle: turn the copies to follow it")}},
             {"ids", "type"}),
        tool("list_edges", "The sharp edges of an object that finish_edges can work on.",
             {{"id", integer()}}, {"id"}, Kind::Read),
        tool("finish_edges", "Round or bevel edges. Leave out edges to do all of them.",
             {{"id", integer()},
              {"edges", {{"type", "array"}, {"items", {{"type", "integer"}}},
                         {"description", "Edge numbers from list_edges"}}},
              {"size", number("mm")},
              {"style", choice({"round", "bevel"})}},
             {"id", "size"}),
        tool("hollow_object", "Turn a solid into a shell, closed or open on one side.",
             {{"id", integer()}, {"wall", number("mm")},
              {"open_side", choice({"none", "top", "bottom", "front", "back", "left", "right"})}},
             {"id", "wall"}),
        tool("blend_clay", "Melt objects into one smooth clay skin that can be sculpted.",
             {{"ids", ids()},
              {"softness", number("How far surfaces flow into each other, mm (default 3)")},
              {"detail", choice({"low", "medium", "high", "very_high"})}},
             {"ids"}),
        tool("sculpt", "Brush a clay object. Each point is moved to the nearest spot on the "
             "surface. For fine features use a small radius: the surface gets finer under it.",
             {{"id", integer()},
              {"mirror", flag("Repeat on the other side, left to right (default true)")},
              {"add_detail", flag("Make the surface finer under small brushes (default true)")},
              {"strokes",
               {{"type", "array"}, {"minItems", 1}, {"maxItems", 100},
                {"items",
                 {{"type", "object"},
                  {"properties",
                   {{"brush", choice({"pull", "push", "puff", "smooth", "flatten", "grab",
                                       "crease", "pinch", "ridge"})},
                    {"point", point("Where, mm in the scene")},
                    {"to", point("grab: where to drag that spot to. Other brushes: draw a "
                                 "line from point to here")},
                    {"radius", number("mm")},
                    {"strength", number("0 to 1, default 0.5")},
                    {"repeat", integer("How many touches, 1 to 30")}}},
                  {"required", {"brush", "point", "radius"}}}}}}},
             {"id", "strokes"}),
        tool("undo", "Undo the last change.", {{"steps", integer()}}),
        tool("redo", "Redo what was undone.", {{"steps", integer()}}),
        tool("export_model", "Save the visible objects as a file for printing or other programs, "
             "in the person's Documents/TinkerFab AI folder. Never overwrites.",
             {{"file_name", text("Name without folders or extension")},
              {"format", choice({"stl", "3mf", "obj", "step"})}},
             {"file_name", "format"}),
        tool("save_project", "Save a copy of the project into Documents/TinkerFab AI. Never "
             "overwrites.",
             {{"file_name", text("Name without folders or extension")}}, {"file_name"}),
    });
}

} // namespace

const Json& tools()
{
    static const Json all = build();
    return all;
}

} // namespace tf::mcp
