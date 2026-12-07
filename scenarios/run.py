"""Generate a replay on a locally supplied map and check it against its reference fingerprint."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BIN = ROOT / "artifacts/scenarios"
FIGHTING_SPIRIT = "21b375a4e9101197a5fc215352da3c672206bb84b32cda95a3d34332ee3e30d4"
NINE_POOL = {
    "depot": "0a9fd60c99ef0f1cbb309e42e6f6bc39e39f3d23c49fd526476dbd764baba356",
    "12": "4719b2a9fcc46b189c3ca686984035cac0f31ac2fb33a7fda2781abf7c4526b0",
}
FIRST_CONTACT = "2111476efd5763a93fbb9639c5a5cff452df5fb2e91f5042fbdd9b05753bdeab"


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def map_section(source, work):
    kind = source.suffix.lower()
    if not source.is_file():
        raise ValueError(f"Missing map or replay: {source}")
    if kind == ".chk":
        return source
    if kind in (".scm", ".scx"):
        target = work / "scenario.chk"
        subprocess.run([BIN / "extract-map", source, target], check=True)
        return target
    if kind == ".rep":
        subprocess.run(["go", "run", "./cmd/screpsections", "--replay", source, "--out-dir", work],
                       cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
        return work / (source.stem + ".chk")
    raise ValueError("Supply a .scm, .scx, .chk or .rep from the specified map revision.")


def generate(options, temp):
    chk = map_section(options.map.resolve(), temp)
    game = temp / "game.rep"
    digest = sha(chk)
    env = {k: v for k, v in os.environ.items() if not k.startswith("BW_FS_")}
    install = options.install.expanduser().resolve()
    if not (install / ".build.info").is_file():
        raise ValueError(f"Select the StarCraft installation folder containing .build.info: {install}")
    reference = None
    if options.scenario == "four-pool":
        layouts = json.loads((HERE / "asl-four-pool/entrances.json").read_text())
        slug = next((key for key, layout in layouts.items() if layout["chk_sha256"] == digest), None)
        if slug is None:
            raise ValueError("The map does not match any of the seven ASL 22 revisions.")
        starts = {s["slot"]: s for s in layouts[slug]["starts"]}
        z, t = options.zerg_slot, options.terran_slot
        if z == t or z not in starts or t not in starts:
            raise ValueError(f"Choose two different spawn slots from {list(starts)} on {slug}.")
        gates = temp / "gates.txt"
        gates.write_text("".join(" ".join(map(str, gate)) + "\n" for gate in starts[t]["gates"]))
        cmd = [BIN / "four-pool", chk, game, str(z), str(t), gates, "1792238400", install]
        refs = json.loads((HERE / "asl-four-pool/expected.json").read_text())
        case = f"{slug}-z{z}-t{t}"
        reference = refs[case]
        expected_sha = reference["sha256"]
    else:
        if digest != FIGHTING_SPIRIT:
            raise ValueError("This opening requires Fighting Spirit 1.4. The supplied CHK fingerprint differs.")
        if options.scenario == "nine-pool":
            data = HERE / "nine-pool"
            case = f"nine-pool-{options.scout}"
            expected_sha = NINE_POOL[options.scout]
            env.update(STARCRAFT_INSTALL=str(install), BW_FS_SCOUT_ROUTE=f"top-right-first-{options.scout}",
                       BW_FS_DEFENSE_CUE="none")
            cmd = [BIN / "nine-pool", chk, data / "gate-3.txt", data / "starts.txt", "1", "3", "rax-expand",
                   "direct", "none", data / "gate-1.txt", game, "-"]
        else:
            case = "tank-expand"
            expected_sha = FIRST_CONTACT
            cmd = [BIN / "tank-expand", chk, install, game, "bunker-first", "-1", "fire", "5434", "99"]
    output = subprocess.check_output(cmd, text=True, env=env)
    if sha(game) != expected_sha:
        raise ValueError(f"{case} produced an unexpected replay fingerprint.")
    if reference:
        if json.loads(output)["arrivalFrame"] != reference["frame"] or sha(game.with_suffix(".commands.tsv")) != reference["commands"]:
            raise ValueError(f"{case} produced an unexpected arrival frame or command trace.")
    (temp / "events.txt").write_text(output)
    return case


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="scenario", required=True)
    four = commands.add_parser("four-pool", help="ASL 22 Zergling arrival against an 11 Barracks")
    four.add_argument("--zerg-slot", type=int, default=0)
    four.add_argument("--terran-slot", type=int, default=1)
    nine = commands.add_parser("nine-pool", help="Fighting Spirit cross-spawn scouting")
    nine.add_argument("--scout", choices=("depot", "12"), default="depot")
    tank = commands.add_parser("tank-expand", help="Fighting Spirit factory expand against a range Dragoon")
    for command in (four, nine, tank):
        command.add_argument("map", type=Path, help="local map, uncompressed CHK, or replay containing the map")
        command.add_argument("output", type=Path, help="new directory for the verified replay and measurements")
        command.add_argument("--install", type=Path, default=os.getenv("STARCRAFT_INSTALL", "/Applications/StarCraft"))
    args = parser.parse_args()
    dest = args.output.absolute()
    if not (BIN / args.scenario).is_file():
        parser.error("Build the local controllers with make scenarios.")
    if dest.exists() or dest.is_symlink():
        parser.error(f"Choose a new output directory: {dest}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    try:
        with tempfile.TemporaryDirectory(prefix=".scenario-", dir=dest.parent) as directory:
            temp = Path(directory)
            case = generate(args, temp)
            ready = temp / "verified"
            ready.mkdir()
            for name in ("game.rep", "events.txt", "game.commands.tsv"):
                if (temp / name).exists():
                    (temp / name).rename(ready / name)
            ready.rename(dest)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
    print(f"{case}: {dest / 'game.rep'}")


if __name__ == "__main__":
    main()
