#!/usr/bin/env python3
"""Run the desktop keyboard regression with Qt6Widgets and Qt6Test only.

Like test-gridmanager-profiles.py, this compiles production methods against an
isolated model/grid adapter. It exercises Qt widget focus and selection, not the
Wayland compositor or desktop services. Pass QtTest arguments after the script.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PANEL = ROOT / "gxde-desktop-panel"


def main():
    canvas = PANEL / "view/canvasgridview.cpp"
    source = canvas.read_text()
    methods = []
    for name in ("event", "eventFilter", "moveCursor", "moveCursorGrid",
                 "handleArrowKey", "firstIndex", "lastIndex", "setSelection",
                 "isIndexHidden", "visualRegionForSelection"):
        matches = list(re.finditer(
            rf"^(?:inline )?\w+ CanvasGridView::{name}\(", source, re.MULTILINE))
        if not matches:
            raise RuntimeError(f"Production method not found: {name}")
        for match in matches:
            end = source.index("\n}\n", match.start()) + 3
            line = source.count("\n", 0, match.start()) + 1
            methods.append(f'#line {line} "{canvas}"\n{source[match.start():end]}\n')

    private = (PANEL / "view/private/canvasviewprivate.h").read_text()
    cursor = re.search(r"^\s*(\w+\s+currentCursorIndex;)", private, re.MULTILINE)
    if not cursor:
        raise RuntimeError("Production cursor state not found")

    flags = shlex.split(subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "Qt6Widgets", "Qt6Test"], text=True))
    libexec = subprocess.check_output(
        ["qmake6", "-query", "QT_HOST_LIBEXECS"], text=True).strip()
    test = ROOT / "tests/desktop-keyboard-focus.cpp"
    with tempfile.TemporaryDirectory(prefix="gxde-desktop-keyboard-") as directory:
        build = Path(directory)
        (build / "production-canvas-methods.h").write_text("".join(methods))
        (build / "production-cursor-state.h").write_text(cursor.group(1) + "\n")
        (build / "runtime").mkdir(mode=0o700)
        env = dict(os.environ, TMPDIR=directory, XDG_RUNTIME_DIR=str(build / "runtime"))
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
        subprocess.run([str(Path(libexec) / "moc"), str(test), "-o",
                        str(build / "desktop-keyboard-focus.moc")], check=True, env=env)
        binary = build / "desktop-keyboard-focus"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++17", "-fPIC", f"-I{build}", f"-I{PANEL}", str(test),
            str(PANEL / "model/dfileselectionmodel.cpp"), "-o", str(binary), *flags]
        print("+", shlex.join(command), flush=True)
        subprocess.run(command, check=True, env=env)
        subprocess.run([str(binary), *sys.argv[1:]], check=True, env=env)


if __name__ == "__main__":
    main()
