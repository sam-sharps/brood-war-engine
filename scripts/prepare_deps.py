"""Prepare the source checkouts used by the macOS and WebAssembly builds."""
import fcntl
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
EXTERNAL = ROOT / "external"
OPENBW_PATCH = ROOT / "patches/openbw/0001-openbw-remastered-compat-rollup.patch"


def git(directory, *args, capture=False):
    return subprocess.run(["git", "-C", directory, *args], check=True,
                          text=True, stdout=subprocess.PIPE if capture else None).stdout


def prepare(name, remote, commit, patch=None):
    destination = EXTERNAL / name
    patch_hash = hashlib.sha256(patch.read_bytes()).hexdigest() if patch else "-"
    if destination.exists():
        marker = destination / ".git/viewer-dependency"
        expected = marker.read_text().splitlines() if marker.is_file() else []
        if (len(expected) != 2 or expected[0] != patch_hash
                or git(destination, "rev-parse", "HEAD", capture=True).strip() != commit
                or git(destination, "write-tree", capture=True).strip() != expected[1]
                or subprocess.run(["git", "-C", destination, "diff", "--quiet"]).returncode != 0):
            raise SystemExit(f"{destination} differs from the pinned source. Move it aside and rerun make deps.")
        return

    with tempfile.TemporaryDirectory(prefix=f".{name}-", dir=EXTERNAL) as temporary:
        checkout = Path(temporary) / name
        checkout.mkdir()
        git(checkout, "init", "-q")
        git(checkout, "remote", "add", "origin", remote)
        git(checkout, "fetch", "--no-tags", "--depth=1", "origin", commit)
        git(checkout, "checkout", "--quiet", "--detach", commit)
        if patch:
            git(checkout, "apply", "--index", "--whitespace=nowarn", patch)
        tree = git(checkout, "write-tree", capture=True).strip()
        (checkout / ".git/viewer-dependency").write_text(f"{patch_hash}\n{tree}\n")
        checkout.rename(destination)


if __name__ == "__main__":
    EXTERNAL.mkdir(exist_ok=True)
    with (EXTERNAL / ".dependencies.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        prepare("openbw", "https://github.com/OpenBW/openbw.git",
                (ROOT / "patches/openbw/base.txt").read_text().strip(), OPENBW_PATCH)
        prepare("CascLib", "https://github.com/ladislav-zezula/CascLib.git",
                "9fb2d3894198d44dee2ec56c0d48b49727a124d8")
