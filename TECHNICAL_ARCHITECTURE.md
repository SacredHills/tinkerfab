# Technical architecture

## Layers

```
src/app   tfapp    Qt widgets, OpenGL viewport, file dialogs
src/core  tfcore   scene model, OCCT geometry, undo, serialization (no Qt)
```

`tfcore` never includes Qt, so geometry is testable without a display.

## Scene model

A `Document` is a list of `Node`s. A node is a parametric primitive (kind, size,
radius, sides, wall) or a group (operation plus child nodes), with a transform:
`p' = position + R(rotation) * S(scale) * p`. Local geometry is centred on the
origin. Rotation is applied X, then Y, then Z. Units are always millimetres
internally; other units are display only.

- Primitive `scale` is only +1/-1 (mirroring); resizing changes `size`.
- Group `scale` is free, so a group can be stretched without rebuilding children.
- Ungrouping composes transforms. A stretched group containing rotated parts would
  need shear, which the model cannot express, so it is refused with a message.

Nodes in a document are immutable. An edit copies the node, validates the new
geometry and only then commits, so a failed operation leaves the model untouched.
Undo/redo keeps snapshots of the node list; unchanged nodes are shared. A mouse
drag is one "interaction" and one undo step.

## Geometry (OCCT)

`Geometry.cpp` builds each node's B-Rep. Groups fuse the solid children and cut
the holes (or intersect all children) with OCCT booleans, then check the result
with `BRepCheck_Analyzer` and reject empty volumes. B-Reps and tessellations are
cached per node, keyed on the parameters that affect local geometry; moving or
rotating reuses them. Meshes are for display, picking and STL only. The B-Rep is
never replaced by a mesh.

Stretched round shapes and groups go through `BRepBuilderAPI_GTransform`, which
turns analytic surfaces into B-splines in STEP output. Unstretched shapes stay
analytic.

## Rendering

`Viewport` is a `QOpenGLWidget` (3.3 core). One shader draws lit faces, striped
translucent holes and flat lines. The selection outline is a stencil silhouette.
Handles, labels, navigation cube and axes are painted over the GL scene with
`QPainter`, which keeps hit-testing in screen space. If a 3.3 context or the
shaders are unavailable, the viewport shows an explanation (this fallback has not
been exercised on real unsupported hardware).

## Serialization

`.cadproj` is JSON: `format`, `version`, `units`, `snapStep`, `camera`,
`objects` (the node tree, parameters only). Loading rebuilds and validates all
geometry before replacing the open document. Saving writes a temporary file,
copies the old file to `.bak`, then renames. Autosaves live in the app data
folder, with a lock file per running instance so that only files from dead
sessions are offered for recovery.

## Threading

Everything runs on the UI thread. Large boolean operations will block the window.
Moving them to a worker is on the roadmap; OCCT shapes must then not be shared
between threads while being meshed.
