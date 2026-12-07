# Browser replay viewer

Open an ordinary `.rep` in a browser using Classic or Remastered artwork from your own StarCraft: Remastered installation. The page reads your files through its file pickers. Replay decoding, simulation, and rendering run locally in WebAssembly.

## Run it

Install the native build tools listed under [macOS setup](../AGENTS.md#macos-setup) and Emscripten (`brew install emscripten` on macOS). Run these commands from the repository root.

```sh
make web
python3 web/pack.py --output ~/BroodWar.graphics.gz
python3 -m http.server 8080 --bind 127.0.0.1 --directory artifacts/web
```

Open [the local viewer](http://127.0.0.1:8080). Choose the graphics pack, then choose or drop a replay. To use a different installation, pass `--install "/path/to/StarCraft"` to the packer. Point it at the folder containing `.build.info`. Recreate your pack after updating the game. The pack belongs on your device, outside the source tree and web server's document root.

Use the timeline to seek, the minimap or arrow keys to pan, and a box drag to select units. Full-screen playback supports edge scrolling. **Vision** switches between the observer and a player's fog. A backward seek restarts simulation at the opening frame, so seeking late in a long game can take time.

## Remastered graphics

The browser uses Classic graphics as soon as you open a replay. To enable Remastered for that replay, install Node.js and Pillow (DDS and WebP support) and run the local preparation tool:

```sh
python3 -m venv ~/.venvs/brood-war-hd
~/.venvs/brood-war-hd/bin/pip install Pillow
~/.venvs/brood-war-hd/bin/python web/prepare_hd.py \
  --replay "/path/to/game.rep" --assets ~/BroodWar.graphics.gz \
  --output ~/BroodWar-HD/game
```

Choose that folder under **Remastered artwork**. The viewer checks its replay hash and switches to Remastered. The **Graphics** menu switches between Classic and Remastered at the current game frame. For a different replay, prepare another folder. Use `--install` for a nonstandard StarCraft installation. Keep these folders outside the directory served by the web server.

Preparation runs the replay to inventory its animation frames and reads the matching HD2 terrain, creep, unit and effect artwork from the installed game. Drawing uses OpenBW's sprite positions, animation frames, team colors and fog. Blizzard's dynamic lighting and animated water are outside this renderer. Supported image modifiers include ordinary team-colored sprites, shadows, cloaking, and Protoss warp effects. If the preparation tool encounters unsupported artwork it reports the image or modifier. A missing file, mismatched folder or unavailable WebGL context leaves Classic playback available.

The output of `make web` contains the viewer, its decoders and display labels. Game assets and replays stay on the user's machine.
