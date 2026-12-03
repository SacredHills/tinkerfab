# Development roadmap

Legend: `[x]` implemented and tested, `[~]` partial, `[ ]` not started.
A phase is complete only when every item is `[x]` and its criterion holds on
Windows, Linux and macOS.

## Phase 1: Application foundation
Criterion: a working app that creates, displays and manipulates basic 3D objects.

- [x] CMake project, Qt application, main window
- [x] OpenGL viewport: orbit, pan, zoom, perspective/orthographic, standard views
- [x] Grid, axis indicator, navigation cube, selection outline
- [x] Shape library (12 basic shapes, search), object selection
- [~] Cross-platform: builds and all tests pass in CI on Linux, Windows and macOS
      (Apple Silicon). Windows CI has no OpenGL 3.3, so Windows 3D rendering is
      **unverified**. Intel macOS is not tested. Nobody has used the app by hand on
      real hardware on any platform.

## Phase 2: Tinkercad-style modeling
Criterion: smooth, reliable basic modeling. Do not start Phase 4+ until a person
has tried this and agrees.

- [x] Drag and drop, with preview and stacking on other objects
- [x] Resize, height, lift, ground-move and rotation handles; Shift / lock proportions
- [x] Exact size, position, rotation; units; colour; transparency; corner radius
- [x] Solid/hole; union, subtract, intersect with validation and clear errors
- [x] Group/ungroup, align, distribute, mirror, duplicate, copy/paste
- [x] Lock, hide, rename; grid snapping; undo/redo
- [~] Dimension labels and a distance measuring tool (no angle or radius readout)
- [~] Mouse customisation (one option: left-drag rotates)
- [ ] Split by plane or object
- [~] Measuring snaps to corners, midpoints, circle and face centres; dragging
      aligns bounding-box edges and centres with guides. Dragging does not snap a
      vertex to a vertex or face to a tilted face
- [ ] Reusable components and saved user shapes
- [ ] Human usability pass on real hardware

## Phase 3: Project management
- [x] Versioned `.cadproj`, Save/Save As, backup copy
- [x] Autosave every 30 s and crash recovery
- [x] Object browser (visibility, lock, rename, move up/down)
- [~] Project settings: units, snap step, camera
- [~] Version migration: newer files are refused; no old versions exist to migrate
- [~] Import/export: STL, OBJ, STEP, SVG import; STL, STEP export. Imported
      meshes combine with holes only if watertight and at most 50,000 triangles,
      and large ones are slow (about 6 s at 20,000 on a 2-core machine). STEP
      colours and part names are dropped; SVG text and open lines are skipped

## Phase 4: 3D printing
- [~] STL export (binary/ASCII; fixed mesh quality), STEP export
- [~] STL, OBJ, STEP, SVG import (3MF, IGES, DXF not yet)
- [ ] 3MF, OBJ, IGES export; export resolution settings
- [ ] Mesh inspection and repair
- [ ] Wall thickness, overhangs, volume/area/weight display, orientation tools

## Phase 5: Advanced modeling
- [ ] Sketcher and constraints (needs a constraint solver; evaluate licences)
- [ ] Extrude, revolve, sweep, loft, fillet, chamfer, shell, draft, patterns
- [ ] Workplanes
- [~] Text shapes (single line, installed fonts); no mechanical or architectural
      shapes yet

## Phase 6: Parametric history
- [ ] Feature history, editing, suppression, dependency-aware recompute
      (today a group keeps its children, so ungrouping recovers the inputs)

## Phase 7: Polish and release
- [~] Gunmetal dark theme and background colour choice (no light theme switch)
- [ ] Beginner/advanced modes, tutorial, UI scaling
- [ ] Background geometry work with progress and cancel
- [~] Windows installer and portable zip, built and smoke-tested in CI (unsigned,
      no app icon, not yet tried on a real PC)
- [ ] AppImage/deb/rpm, DMG
- [ ] User documentation

## Next tasks, in order
1. Try the app by hand and fix whatever feels wrong in the handles and camera.
2. 3MF import and export.
3. Move group booleans off the UI thread.
4. Split, then geometry snapping and a measure tool.
