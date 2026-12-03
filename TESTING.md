# Testing

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

The UI tests need a display with OpenGL 3.3. On headless Linux:

```sh
LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a -s "-screen 0 1600x1000x24" \
  ctest --test-dir build --output-on-failure
```

(`QT_QPA_PLATFORM=offscreen` does not work: it cannot host `QOpenGLWidget`.)

- `core_tests`: primitives, exact volumes, transforms, booleans, grouping, undo,
  align/mirror, picking, project round trip and bad files, STL and STEP export,
  STL/OBJ/STEP/SVG import, snap points.
- `ui_tests`: drag-and-drop, selection, handles, typed values, units, holes and
  grouping, clipboard, object tree, project opening, autosave, one render check.

The AI connection tests cover both protocol styles, the tools, the file limits and
a round trip through the real helper program. It was also driven by hand with the
official Python MCP client on Linux, and used from Claude Desktop on Windows.

Configure with `-DTINKERFAB_BUILD_TESTS=OFF` to skip them.

CI (`.github/workflows/ci.yml`) runs on Linux, Windows and macOS. The Windows
CI also installs the `.deb` on a clean Ubuntu, and runs the Mac app from its disk
image with the build libraries moved away; both run `--smoke-test` and start the AI
helper. Nobody has yet used the Mac or Linux downloads by hand. The Windows
runner only has OpenGL 3.0, so it sets `TINKERFAB_ALLOW_NO_GL` to skip the render
test.

Not covered by automation: file dialogs, the recovery prompt, high-DPI screens,
and how the controls feel with a real mouse or trackpad.

On macOS with conda-forge libraries and Apple's compiler, two copies of libc++
are loaded. Do not pass `std::` streams into OCCT or other libraries; use their
file-name APIs.
