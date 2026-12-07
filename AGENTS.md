# Repository maintenance

Maintain a single root commit on `main`. Amend the existing commit for reviewed changes. When updating the remote, use a lease against the previously verified remote commit so concurrent work is preserved.

Game assets, replay files, map files, and capture data belong on the player's or researcher's machine. Keep source, dependency notices, scenario policies, and reference fingerprints here.

## macOS setup

Install StarCraft: Remastered through Battle.net and let the download finish. A source build needs the Xcode command-line tools, Git, Python 3.9 or later, CMake, and Go 1.25 or later. With Homebrew, use `brew install cmake go python`. The first build fetches the pinned dependencies.

```sh
make replay-browser
open "build/Brood War Replay Browser.app"
```

The app reads Classic sprites and terrain from the local installation. For an installation outside the usual Applications folders, use **File → Choose StarCraft Installation…** and select the folder containing `.build.info` and `Data`. The built app can be moved into Applications.

Drop a replay onto the app or use **File → Open…**. Space plays or pauses, ⌘F toggles full screen, and ⌘0 fits the map. Pan with the arrow keys, minimap, or screen edges in full screen. Drag to select a group. **Vision** switches between players’ views. Overlays show resources, income, workers, army supply, production, and milestones.

For the WebAssembly viewer, follow the [browser setup and graphics guide](web/README.md). Both Classic and optional replay-specific Remastered graphics come from the player’s installation.

## Run and check a scenario

Use the C++ control session to start a match, issue player commands, inspect state, and save a replay. The Python scenario runner launches the compiled controllers. [Control API](docs/control-api.md)

```sh
make scenarios
python3 scenarios/run.py nine-pool "/path/to/Fighting Spirit 1.4.scx" artifacts/depot-scout --scout depot
```

Choose a fresh output directory. The runner writes `game.rep` and the scouting events there and checks the replay against the saved fingerprint. The scenario guide also covers the Fighting Spirit tank expand and all 58 ASL 22 four-pool routes. [Scenario commands and maps](scenarios/README.md)

Run `make test` for the replay decoder. With a local StarCraft installation and a two-player melee replay, run `make test-local-playback REPLAY="/path/to/game.rep"` to exercise the Mac playback path.

The decoder uses [screp](https://github.com/icza/screp), and the asset reader uses [CascLib](https://github.com/ladislav-zezula/CascLib). See the [OpenBW compatibility patch](patches/openbw) and [third-party notices](notices) when updating dependencies.
