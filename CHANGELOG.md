# Changelog

## 0.1.0 (unreleased)

First version: Open CASCADE geometry core, Qt/OpenGL application, 12 basic shapes,
drag-and-drop modeling with handles and exact values, solid/hole grouping, align,
mirror, undo/redo, `.cadproj` save/load with autosave and recovery, STL and STEP
export. Windows installer and portable zip, Mac disk images (Apple silicon and
Intel) and an Ubuntu package built by CI.

- Group, keep colors: move parts as one without welding them. Sculpted and very
  detailed models can now be grouped. Projects that use it need this version or
  newer.
- Sketch has a Smooth curve tool: click a few points to draw a flowing outline,
  seen while you draw.
- Properties has a Smooth outline button for shapes pulled up from a sketch.
- Resizing round shapes is far faster (a sphere step went from about 850 ms to
  about 1 ms on the development machine).
- Click a size label in the 3D view to type an exact size; labels no longer sit
  under handles.
- Gunmetal grey theme and selectable 3D view background colour.
- The object's height is shown, and typed, beside the top height handle. Height
  above the ground is set with the up arrow or "Z (bottom)".
- AI connection (MCP): an AI app can build, edit and sculpt in the open window,
  take screenshots and export. Off by default, local only, every change undoable.
- Advanced tab: round or bevel chosen edges, hollow out, row/grid and circle
  patterns, screws, nuts and threaded holes, and sketches that extrude or spin.
- Clay sculpting (its own tab beside Shapes): blend shapes into one skin, then pull, push, puff, smooth,
  flatten and grab, with left/right mirroring.
- Finer sculpting: small brushes add detail where they touch; Crease and Pinch
  brushes; a "Very high" blend detail. AI apps can draw brush lines.
- Side panels are fixed in place, with Properties and Advanced as tabs.
- Split tool: cut objects with a flat plane, with a preview.
- OBJ export. Application icon, About box, recent projects, remembered window.
- 3MF import and export (several objects, names and colours on export).
- Grouping runs in the background: the window stays responsive and a slow one can
  be cancelled.
- Measure tool (M): distance and X/Y/Z between points, catching corners,
  midpoints and centres. Dragged objects line up with other objects.
- Text shapes: solid lettering in any installed font, with editable words, letter
  size and thickness; use it as a hole to engrave.
- Import: STL and OBJ meshes, STEP solids, and SVG drawings (pulled up 3 mm,
  then resize the height). File menu, toolbar button, Ctrl+I, or drag a file onto
  the window. Project files are now version 2.
- New rotation controls: curved arrows in the plane they turn, a degree dial on
  hover and while dragging, and click-to-type angles.
- Fixed: exporting sculpted or very detailed models as STL froze the app. STL is now
  written straight from the triangles, and every export runs in the background
  with a Cancel box. STEP now says no to very detailed meshes instead of hanging.
- A Textures tab adds ready-made grips (ridges, diamond knurl, raised dots) and
  vents (slots, round holes, honeycomb) to the top of a part.
- Advanced has a Knurl tool: cut a diamond or straight grip into a round object.
- A selected hole shows how much material is left under it ("Under hole"), and
  a raised object how far it is above the floor. Click the number to set it.
- Fixed: Smooth outline reported "outlines cross themselves" on thin shapes such
  as window bars.
