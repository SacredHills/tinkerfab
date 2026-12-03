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
  align/mirror, picking, project round trip and bad files, STL and STEP export.
- `ui_tests`: drag-and-drop, selection, handles, typed values, units, holes and
  grouping, clipboard, object tree, project opening, autosave, one render check.

Configure with `-DTINKERFAB_BUILD_TESTS=OFF` to skip them.

Not covered by automation: file dialogs, the recovery prompt, high-DPI screens,
and how the controls feel with a real mouse or trackpad.
