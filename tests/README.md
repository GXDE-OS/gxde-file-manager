The reusable Qt compatibility regression suite now lives in **gxde-bernese**.
It covers text layout, filters, blur, window helpers, and fractional-scale
backdrop coordinates without loading DTK or the file manager.

This directory retains file-manager-specific plugin loading, ABI, thread
dispatch and direct Qt-private-symbol checks:

```sh
cmake -S tests -B /tmp/gxde-file-manager-tests \
  -DCMAKE_PREFIX_PATH=/path/to/bernese/install \
  -DGXDE_LIBRARY_DIR="$PWD/build/gxde-file-manager-lib"
cmake --build /tmp/gxde-file-manager-tests
ctest --test-dir /tmp/gxde-file-manager-tests --output-on-failure
```

Run as a normal user (root plugins are disabled). The tests use the offscreen
Qt platform and do not interact with the running desktop.

Desktop keyboard focus and arrow-key navigation can be checked independently
with Qt6Widgets, Qt6Test, a C++17 compiler, qmake6 and Python 3:

```sh
QT_QPA_PLATFORM=offscreen python3 tests/test-desktop-keyboard-focus.py
```

This test does not start desktop services or access desktop files. It covers
activation without a click, active rename editors, empty and existing selections,
stale cursors, and clicks forwarded from wallpaper outside the icon area. Actual
Wayland compositor activation still needs a session-level check.
