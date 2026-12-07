"""Prepare a personal browser asset pack from a StarCraft Remastered installation."""
import argparse
import gzip
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, default=Path("/Applications/StarCraft"))
    parser.add_argument("--output", type=Path, required=True, help="private destination, outside the source and web directories")
    args = parser.parse_args()
    output = args.output.expanduser().resolve()
    install = args.install.expanduser().resolve()
    if not (install / ".build.info").is_file():
        parser.error("choose the StarCraft installation folder containing .build.info")
    if output.is_relative_to(ROOT) or output.is_relative_to(install):
        parser.error("choose a private output path outside the project and game installation")
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["make", "build-casc-probe"], cwd=ROOT, check=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as workspace:
        tmp = Path(workspace)
        assets = tmp / "assets"
        subprocess.run([ROOT / "artifacts/casc/casc_asset_probe", "--install", install,
                        "--export-browser-assets", assets, "--out", tmp / "inventory.json"], check=True)
        packed = tmp / "packed"
        with packed.open("wb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", filename="", mtime=0) as stream:
            for file in sorted(p for p in assets.rglob("*") if p.is_file()):
                name = file.relative_to(assets).as_posix().lower().encode("ascii")
                stream.write(struct.pack("<HI", len(name), file.stat().st_size))
                stream.write(name)
                with file.open("rb") as data:
                    shutil.copyfileobj(data, stream)
        packed.replace(output)
    print(output)


if __name__ == "__main__":
    main()
