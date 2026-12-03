# TinkerFab

A desktop 3D modeling app that aims for the simplicity of Tinkercad on top of a
real CAD kernel (Open CASCADE). C++20, Qt 6, OpenGL 3.3.

**Status: early (0.1.0).** Basic modeling works. Much of the long-term plan is not
built yet; see [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md) for exactly what is.

## What works today

- Drag any of 12 basic shapes into the workspace
- Move, resize and rotate with on-screen handles, or type exact values (mm, cm, in, ft)
- Colours, transparency, solid/hole
- Group (union with holes cut out), keep-only-overlap, ungroup
- Align, space evenly, mirror, duplicate, copy/paste, lock, hide, rename
- Undo/redo
- Group welds shapes into one solid and cuts holes. Group, keep colors
  (Ctrl+Alt+G) only holds them together, so a character keeps its colors and any
  amount of detail; Group does this by itself when parts are too detailed to weld
- Save and open `.cadproj` projects, with autosave, crash recovery and backups
- Measure between any two points, and line objects up by dragging them
- Text shapes in any installed font; change the words, font or letter size later,
  or make it a hole and group it to engrave
- Import STL, OBJ, 3MF, STEP and SVG (File → Import, Ctrl+I, or drop a file on the
  window). SVG drawings arrive 3 mm thick; click the height label to change it.
  Meshes can be cut with holes if they are watertight and at most 50,000
  triangles; detailed ones take several seconds (in the
  background, with Cancel)
- Split objects with a flat cut
- Advanced tools: round or bevel edges, hollow out, patterns, screws, nuts and
  threaded holes, sketch then extrude or spin
- Clay sculpting (the Sculpt tab): blend shapes into one smooth skin and shape it with brushes.
  A small brush makes the skin finer where it touches, and Crease and Pinch cut
  and sharpen lines (zoom in and reduce the brush size for fine work)
- Export STL (binary or text), 3MF, OBJ and STEP
- AI connection: AI apps that support MCP can build in the open window (below)

## Let an AI build with you

TinkerFab includes an [MCP](https://modelcontextprotocol.io/) server, so an AI app
that supports MCP, such as Claude Desktop, can add, change and sculpt objects in
the window you are looking at.

1. Quit the AI app completely (Claude Desktop: its icon by the clock, then Quit).
   While running it can overwrite the settings change.
2. In TinkerFab choose **AI > Connect an AI app…** and press **Add TinkerFab to
   Claude Desktop** (or copy the setup text into another app's MCP settings), then
   open the AI app again.
3. Tick **AI > Allow AI to connect**. It is off until you do, and is remembered.

Then ask, for example, "build me a snowman in TinkerFab". Each AI change is one
Undo step. Nothing listens on the network: the AI app starts `tinkerfab-mcp`, which
talks to TinkerFab through a local pipe or socket for your user account only. The
AI can see the model and screenshots of the 3D view, which it may send to its
provider. It cannot open or import files, and it writes exports and project copies
only as new files in `Documents/TinkerFab AI`. Any program running as you could use
the connection while it is on.

## Download

Open the newest successful run on the
[CI page](https://github.com/SacredHills/tinkerfab/actions/workflows/ci.yml?query=branch%3Amain),
scroll to **Artifacts** and pick your system. GitHub requires you to be signed in,
removes old artifacts after a while, and wraps each download in a zip: unzip it
first. Nothing is code-signed or notarized, so your system may warn you.

**Windows (64-bit):** `TinkerFab-windows-installer` (or `TinkerFab-windows-portable`,
which needs no installation). If SmartScreen warns, choose
**More info > Run anyway**.

**Mac:** `TinkerFab-mac-apple-silicon` (M1 and later) or `TinkerFab-mac-intel`. Open
the `.dmg` and drag TinkerFab into Applications. The first time, macOS refuses to
open it: go to **System Settings > Privacy & Security** and press **Open Anyway**.
If an AI app then cannot start the TinkerFab helper, run
`xattr -dr com.apple.quarantine /Applications/TinkerFab.app` in Terminal.

**Linux (Ubuntu 24.04, 64-bit):** `TinkerFab-linux-ubuntu-deb`. Install it with

```sh
sudo apt install ./tinkerfab_0.1.0_amd64.deb
```

It should also work on distributions built on Ubuntu 24.04, such as Linux Mint 22,
but that is untested. For other distributions, build from source.

## Build

### Linux (Ubuntu 24.04)

```sh
sudo apt install build-essential cmake ninja-build qt6-base-dev libqt6opengl6-dev \
  libocct-foundation-dev libocct-modeling-data-dev libocct-modeling-algorithms-dev \
  libocct-data-exchange-dev libtbb-dev libgtest-dev libspdlog-dev nlohmann-json3-dev
cmake -S . -B build -G Ninja
cmake --build build
./build/tinkerfab
```

### Windows and macOS (conda-forge)

Install [micromamba](https://mamba.readthedocs.io/) or Miniforge. On Windows also
install the Visual Studio C++ build tools and use a developer prompt; on macOS the
Xcode command line tools.

```sh
micromamba create -f environment.yml
micromamba activate tinkerfab
cmake -S . -B build -G Ninja
cmake --build build
```

Run `build/tinkerfab.exe` (Windows) or `open build/tinkerfab.app` (macOS).

## Using it

Rotate the view with right-drag, pan with middle-drag (or Shift + right-drag), zoom
with the wheel. To make a hole, select a shape, press **Hole**, select it together
with a solid and press **Group**. *Help > Controls* lists the rest.

## Dependencies and licenses

| Library | License |
|---|---|
| Qt 6 | LGPL-3.0 (or GPL / commercial) |
| Open CASCADE Technology | LGPL-2.1 with OCCT exception |
| spdlog, nlohmann/json | MIT |
| GoogleTest (tests only) | BSD-3-Clause |

Qt and OCCT are linked dynamically. Binary releases must ship their license texts
and let users replace those libraries. This project itself does not have a license
yet; the owner needs to choose one.
