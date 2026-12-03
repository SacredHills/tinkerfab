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
- [~] Split by an axis-aligned plane (no tilted planes, no split by another object,
      no alignment pins)
- [~] Measuring snaps to corners, midpoints, circle and face centres; dragging
      aligns bounding-box edges and centres with guides. Dragging does not snap a
      vertex to a vertex or face to a tilted face
- [ ] Reusable components and saved user shapes
- [ ] Human usability pass on real hardware

## Phase 3: Project management
- [x] Versioned `.cadproj`, Save/Save As, backup copy
- [x] Autosave every 30 s and crash recovery
- [x] Object browser (visibility, lock, rename, move up/down)
- [~] Grouping: welding is limited to meshes of 50,000 triangles; keep-colors
      groups have no limit but cannot be split or shaped until ungrouped
- [~] Project settings: units, snap step, camera
- [~] Version migration: newer files are refused; no old versions exist to migrate
- [~] Import/export: STL, OBJ, 3MF, STEP, SVG import; STL, 3MF, STEP
      export. 3MF colours and print settings are not read. Imported
      meshes combine with holes only if watertight and at most 50,000 triangles,
      and large ones are slow (about 6 s at 20,000 on a 2-core machine). STEP
      colours and part names are dropped; SVG text and open lines are skipped

## Phase 4: 3D printing
- [~] STL export (binary/ASCII; fixed mesh quality), STEP export
- [~] STL, OBJ, 3MF, STEP, SVG import (IGES, DXF not yet)
- [~] 3MF and OBJ export (no IGES; no export resolution settings)
- [ ] Mesh inspection and repair
- [ ] Wall thickness, overhangs, volume/area/weight display, orientation tools

## Phase 5: Advanced modeling
- [~] Sketching: lines, smooth points, rectangles and circles; no constraints, no
      re-editing a sketch (constraints need a solver; evaluate licences)
- [~] Extrude, revolve, fillet, chamfer, shell, grid and circle patterns (results
      are baked solids; no sweep, loft or draft)
- [x] Screws, nuts and threaded holes (60 degree thread, built as triangle meshes;
      fit gap not yet verified with test prints)
- [ ] Workplanes
- [~] Clay sculpting (blend shapes, brushes, mirroring, finer triangles under
      small brushes; no painting or masking; triangles are only ever added until
      "Even out" rebuilds the whole skin, which softens fine creases)
- [~] Text shapes (single line, installed fonts); no mechanical or architectural
      shapes yet

- [~] AI connection over MCP (no import, no Cancel for a slow AI operation, no
      close-up screenshots)

## Phase 6: Parametric history
- [ ] Feature history, editing, suppression, dependency-aware recompute
      (today a group keeps its children, so ungrouping recovers the inputs)

## Phase 7: Polish and release
- [~] Gunmetal dark theme and background colour choice (no light theme switch)
- [ ] Beginner/advanced modes, tutorial, UI scaling
- [~] Grouping runs in the background with Cancel (no percentage; a cancelled job
      finishes unseen; resizing and loading still run on the UI thread)
- [~] Windows installer and portable zip, built and smoke-tested in CI (unsigned)
- [~] Mac disk images (not notarized) and an Ubuntu 24.04 `.deb`, smoke-tested in CI
- [ ] AppImage or rpm for other Linux distributions; code signing
- [ ] User documentation

## Next tasks, in order
1. Try the app by hand and fix whatever feels wrong in the handles and camera.
2. Angle and radius measuring.
