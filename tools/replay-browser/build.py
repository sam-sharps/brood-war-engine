"""Build the macOS replay browser. Game data is opened at runtime."""

import argparse
import ctypes
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DEFAULT_APP = ROOT / "build/Brood War Replay Browser.app"


def run(*command):
    subprocess.run(command, cwd=ROOT, check=True)


def install(app, destination):
    if not destination.exists():
        app.rename(destination)
        return
    old_info = plistlib.loads((destination / "Contents/Info.plist").read_bytes())
    new_info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    if old_info["CFBundleIdentifier"] != new_info["CFBundleIdentifier"]:
        raise ValueError(f"Another application occupies {destination}")
    # Both bundles are on the same volume. Readers see the old or the finished new app.
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.renamex_np(os.fsencode(app), os.fsencode(destination), 2) != 0:  # RENAME_SWAP
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=DEFAULT_APP, help="destination .app")
    args = parser.parse_args()
    destination = args.output.expanduser().resolve()
    if destination.suffix != ".app":
        parser.error("--output must name an .app bundle")
    destination.parent.mkdir(parents=True, exist_ok=True)
    run("make", "build-openbw-renderer")
    with tempfile.TemporaryDirectory(dir=destination.parent, prefix=".replay-browser-") as working:
        stage = Path(working)
        app = stage / destination.name
        contents = app / "Contents"
        resources = contents / "Resources"
        bin_dir = resources / "bin"
        macos = contents / "MacOS"
        bin_dir.mkdir(parents=True)
        macos.mkdir()
        shutil.copy2(HERE / "Info.plist", contents)
        shutil.copytree(ROOT / "notices", resources / "Notices")
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        run("xcrun", "swiftc", "-O", *sorted(HERE.glob("*.swift")), "-o", macos / info["CFBundleExecutable"])
        run("go", "build", "-trimpath", "-o", bin_dir / "screpsections", "./cmd/screpsections")
        renderer = bin_dir / "openbw_render_frame"
        shutil.copy2(ROOT / "artifacts/render/openbw_render_frame", renderer)
        run("strip", "-x", renderer)
        run("install_name_tool", "-rpath", "@loader_path/../../external/CascLib/build",
            "@loader_path/../../Frameworks", renderer)
        framework = contents / "Frameworks/casc.framework"
        framework.parent.mkdir()
        shutil.copytree(ROOT / "external/CascLib/build/casc.framework", framework, symlinks=True)
        binaries = [macos / info["CFBundleExecutable"], renderer, bin_dir / "screpsections", framework / "casc"]
        builds = (subprocess.check_output(["xcrun", "vtool", "-show-build", binary], text=True) for binary in binaries)
        minimums = re.findall(r"^\s*minos ([0-9.]+)", "\n".join(builds), re.MULTILINE)
        info["LSMinimumSystemVersion"] = max(minimums, key=lambda value: tuple(map(int, value.split("."))))
        (contents / "Info.plist").write_bytes(plistlib.dumps(info))
        for binary in (framework, renderer, bin_dir / "screpsections", app):
            run("codesign", "--force", "--sign", "-", binary)
        run("codesign", "--verify", "--deep", "--strict", app)
        install(app, destination)
    print(destination)


if __name__ == "__main__":
    main()
