# Control a game headlessly

Use `fable::control_session` to play one or both sides of a new game. Your controller runs in the same process as the engine. It reads the current state, submits ordinary player commands, and decides when to advance the simulation. It can stop on a game event and save a replay with the map, setup, and commands. [C++ session API](../src/openbw_control_session.h)

The live interface is C++17. From Python or another language you can launch a compiled controller, pass it parameters, and read its results. The included Python runner does this for three openings. The release has no Python binding or network service for individual frame-by-frame commands. The replay viewers consume recorded games. [Scenario runner](../scenarios/run.py) · [Available openings](../scenarios/README.md)

## Run a minimal agent

The [train-worker example](../examples/train_worker.cpp) starts Terran in physical slot 0 and Zerg in slot 1, selects the starting Command Center, and queues an SCV. The controller counts completed SCVs each frame and stops on the first frame that the count increases. Both sides' other workers remain idle to isolate the order.

From the repository root on macOS, supply a local melee map with playable starts in slots 0 and 1. These commands use an ASL 22 Odyssey map. Use a new replay filename each time.

```sh
make control-example
artifacts/scenarios/extract-map "/path/to/Odyssey.scx" artifacts/control-example/map.chk
artifacts/control-example/train-worker "/Applications/StarCraft" \
  artifacts/control-example/map.chk artifacts/control-example/worker.rep
```

On ASL 22 Odyssey with seed 12345, the example prints `frame=302 starting_scvs=4 completed_scvs=5 banked_minerals=0`. Opening the saved replay in the viewer shows four completed SCVs at frame 301 and five at frame 302. The replay header counts 303 frames, including frame 0. You can also extract the command stream, embedded CHK and header from a local replay using the decoder.

```sh
go run ./cmd/screpsections --replay artifacts/control-example/worker.rep \
  --out-dir artifacts/control-example/decoded
```

## Write a controller

| Operation | Calls and conventions |
| --- | --- |
| Start | Construct `control_session(load_asset, chk_bytes, seed, players)`. Each `control_player` specifies a physical slot, race, raw force, name, and optional color. Use slots with valid starting locations. The default mode is Melee. Pass `control_game_mode::one_on_one` with two players and both raw forces set to zero to use One on One. [Local CASC asset reader](../src/installed_game_data.h) |
| Observe | Read `state().current_frame`, `state().current_minerals[slot]`, and `state().player_units[slot]`. Units expose position, type, build queue and current orders. `game().funcs()` supplies queries such as `u_completed(&unit)`. These are observer-level reads. A scouting policy should test the acting player's visibility before reacting to enemy information. [Scout visibility example](../scenarios/nine-pool/scout_policy.h) |
| Act | `submit(slot, packet)` takes one action opcode and its payload. The session adds the player and current frame. Select a producer before sending its Train order. Reuse the existing Select, Move, Build, Gather and Train encoders and admission checks when expanding an opening. Valid attempts that the engine rejects return `false` and still appear in the replay. After an accepted command, inspect the queue or unit order to confirm the intended effect. [Example command helpers](../src/openbw_rush_opening.h) |
| Advance | `advance_to(frame)` uses an absolute frame number. Advance one frame to catch a first occurrence precisely, or step to the next decision frame if intermediate states do not matter. The session advances forward. To compare two policies, start two sessions with identical inputs and a fixed seed. |
| Finish | `player_result(slot)` returns the last recorded victory state and frame for that slot. The controller may also stop before victory once its measurement is complete. `save_legacy_replay(new_path)` writes a standalone replay for a legacy-profile session. `recorded_commands()` returns the framing and orders only, so retain the scenario inputs if you use those bytes separately. |

The example uses default capacities and the legacy replay writer. An experimental Remastered writer is available for callers supplying compatible profiles and template sections. [Modern writer and template types](../src/openbw_modern_replay.h)

## Adapt a two-sided opening

The [four-pool controller](../scenarios/asl-four-pool/controller.cpp) is a worked example of a policy that reacts to state. In `Match::tick()`, Zerg spends minerals on a Spawning Pool, morphs larvae when the Pool finishes, and orders the Zerglings toward the ramp. In the same frame loop, Terran trains SCVs and builds its Depot, Barracks and Marine. The controller checks successive Zergling positions against the entrance on every frame.

```sh
make scenarios
python3 scenarios/run.py four-pool "/path/to/Odyssey.scx" artifacts/arrival \
  --zerg-slot 0 --terran-slot 1
```

For this route, the first Zergling crosses at frame 3160 with six Zerglings alive. The Barracks finished and Terran ordered a Marine at frame 3159. The output directory contains `events.txt`, `game.commands.tsv` and `game.rep`. You can inspect when each side issued an order or play the recording. The Python runner checks this published opening against its reference hashes. For a new policy, adapt the controller and call its executable directly during development, then establish your own expected results.
