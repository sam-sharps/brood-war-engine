"""Prepare Remastered HD2 artwork locally for one Brood War replay."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE / 'hd'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--replay', type=Path, required=True)
    parser.add_argument('--assets', type=Path, required=True, help='your personal Classic graphics pack')
    parser.add_argument('--install', type=Path, default=Path('/Applications/StarCraft'))
    parser.add_argument('--output', type=Path, required=True, help='a new private directory outside the source tree')
    args = parser.parse_args()
    try:
        from sprites import bake
        from terrain import pack
    except ModuleNotFoundError as exc:
        if exc.name == 'PIL':
            parser.error('Install Pillow in your Python environment to decode the original DDS textures')
        raise
    install, replay, assets, out = (p.expanduser().resolve() for p in (args.install, args.replay, args.assets, args.output))
    if out.is_relative_to(ROOT) or out.is_relative_to(install) or out.exists():
        parser.error('choose a new private output folder outside the project and the game installation')
    if not (install/'.build.info').is_file() or not assets.is_file() or not replay.is_file():
        parser.error('supply the StarCraft installation, a personal graphics pack and a replay')
    engine = ROOT/'artifacts/web'
    if not (engine/'engine.mjs').is_file():
        parser.error('run make web first')
    subprocess.run(['make','build-casc-probe'],cwd=ROOT,check=True)
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as folder:
        work = Path(folder)
        playback = work/'game.bwv'
        subprocess.run(['go','run','./cmd/screpsections','--browse-replay',replay,'--work-dir',work,
                        '--browser-input',playback],cwd=ROOT,check=True)
        inventory = work/'sprites-in-replay.json'
        subprocess.run(['node',HERE/'hd/inventory.mjs',engine,assets,inventory,playback],check=True)
        result = work/'graphics'
        tileset = pack(work/(replay.stem+'.chk'),result,install)
        bake(json.loads(inventory.read_text()),result,install,tileset)
        info = {'format':'brood-war-hd2-v1','replaySHA256':hashlib.sha256(replay.read_bytes()).hexdigest(),'tileset':tileset}
        (result/'replay.json').write_text(json.dumps(info,indent=2)+'\n')
        result.rename(out)
    print(f'Choose {out} as the replay’s Remastered artwork folder.')


if __name__ == '__main__':
    main()
