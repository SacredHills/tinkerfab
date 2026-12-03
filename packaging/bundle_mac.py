#!/usr/bin/env python3
"""Make a self-contained TinkerFab.app and .dmg from a conda-forge build.

    python3 packaging/bundle_mac.py build "$CONDA_PREFIX" dist

Every library that is not part of macOS is copied into the app, which is then
signed ad hoc (it is not notarized).
"""
import json
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, text=True,
                          capture_output=True).stdout


def references(binary):
    """The libraries a binary loads, other than itself."""
    own = run("otool", "-D", binary).splitlines()[1:]
    lines = run("otool", "-L", binary).splitlines()[1:]
    names = [line.split(" (compatibility")[0].strip() for line in lines]
    return [n for n in names if n not in own]


def rpaths(binary):
    lines = run("otool", "-l", binary).splitlines()
    return [lines[i + 2].split()[1] for i, line in enumerate(lines)
            if line.strip() == "cmd LC_RPATH"]


def main(build, prefix, out):
    app = out / "TinkerFab.app"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    shutil.copytree(build / "tinkerfab.app", app, symlinks=True)
    contents = app / "Contents"
    programs = [contents / "MacOS" / "tinkerfab", contents / "MacOS" / "tinkerfab-mcp"]
    frameworks = contents / "Frameworks"
    resources = contents / "Resources"
    frameworks.mkdir(exist_ok=True)
    resources.mkdir(exist_ok=True)

    # Qt loads these at run time, so nothing links to them.
    plugins = prefix / "lib" / "qt6" / "plugins"
    loaded = []
    for kind, pattern in (("platforms", "libqcocoa.dylib"), ("styles", "*.dylib")):
        found = list((plugins / kind).glob(pattern))
        if kind == "platforms" and not found:
            raise SystemExit(f"no Qt platform plugin in {plugins}")
        (contents / "PlugIns" / kind).mkdir(parents=True, exist_ok=True)
        for plugin in found:
            copy = contents / "PlugIns" / kind / plugin.name
            shutil.copy2(plugin, copy)
            loaded.append(copy)
    (resources / "qt.conf").write_text("[Paths]\nPlugins = PlugIns\n")

    # Copy libraries in, following what each one loads in turn.
    waiting = [(b, b) for b in programs] + [(p, prefix / "lib" / "qt6" / "plugins" / p.parent.name / p.name)
                                            for p in loaded]
    copied = {}
    binaries = []
    while waiting:
        binary, came_from = waiting.pop()
        binaries.append(binary)
        binary.chmod(0o755)
        for name in references(binary):
            if name.startswith(("/usr/lib/", "/System/")):
                continue
            file = Path(name).name
            if name.startswith("@loader_path/"):
                source = came_from.parent / name[len("@loader_path/"):]
            elif name.startswith("@rpath/"):
                source = prefix / "lib" / name[len("@rpath/"):]
            else:
                source = Path(name)
            if file not in copied:
                if not source.exists():
                    source = prefix / "lib" / file
                if not source.exists():
                    raise SystemExit(f"{binary.name} needs {name}, which was not found")
                target = frameworks / file
                shutil.copy2(source.resolve(), target)
                target.chmod(0o755)
                copied[file] = target
                waiting.append((target, source.resolve()))
            run("install_name_tool", "-change", name, f"@rpath/{file}", binary)

    for binary in binaries:
        for path in set(rpaths(binary)):
            run("install_name_tool", "-delete_rpath", path, binary)
        if binary.parent == frameworks:
            run("install_name_tool", "-id", f"@rpath/{binary.name}", binary)
    for program in programs:
        run("install_name_tool", "-add_rpath", "@executable_path/../Frameworks", program)

    # The icon.
    iconset = out / "tinkerfab.iconset"
    iconset.mkdir()
    png = SOURCE / "packaging" / "icon" / "tinkerfab.png"
    for size in (16, 32, 128, 256):
        run("sips", "-z", size, size, png, "--out", iconset / f"icon_{size}x{size}.png")
        run("sips", "-z", size * 2, size * 2, png, "--out", iconset / f"icon_{size}x{size}@2x.png")
    run("iconutil", "-c", "icns", iconset, "-o", resources / "tinkerfab.icns")
    shutil.rmtree(iconset)

    # Licenses, including those conda-forge packages ship.
    shutil.copytree(SOURCE / "packaging" / "licenses", resources / "licenses")
    shutil.copy2(SOURCE / "packaging" / "THIRD_PARTY_NOTICES.txt", resources)
    for meta in (prefix / "conda-meta").glob("*.json"):
        record = json.loads(meta.read_text())
        found = Path(record.get("extracted_package_dir", "/nowhere")) / "info" / "licenses"
        if found.is_dir():
            shutil.copytree(found, resources / "licenses" / "packages" / record["name"],
                            dirs_exist_ok=True)

    # Changing a binary breaks its signature, and Apple silicon runs no unsigned code.
    for binary in [*frameworks.iterdir(), *loaded, programs[1]]:
        run("codesign", "--force", "--sign", "-", binary)
    run("codesign", "--force", "--sign", "-", app)
    run("codesign", "--verify", "--deep", "--strict", app)

    oldest = []
    for binary in binaries:
        for line in run("otool", "-l", binary).splitlines():
            if line.strip().startswith("minos "):
                oldest.append(tuple(int(p) for p in line.split()[1].split(".")))
    print(f"{len(copied)} libraries copied; needs macOS {'.'.join(map(str, max(oldest)))}")

    stage = out / "dmg"
    stage.mkdir()
    shutil.copytree(app, stage / app.name, symlinks=True)
    os.symlink("/Applications", stage / "Applications")
    chip = "apple-silicon" if platform.machine() == "arm64" else "intel"
    run("hdiutil", "create", "-volname", "TinkerFab", "-srcfolder", stage, "-ov",
        "-format", "UDZO", out / f"TinkerFab-0.1.0-mac-{chip}.dmg")
    shutil.rmtree(stage)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    main(*(Path(a).resolve() for a in sys.argv[1:]))
