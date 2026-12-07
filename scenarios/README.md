# Generate a replay

Build the controllers on a Mac with StarCraft: Remastered installed.

```sh
make scenarios
```

The commands below take a local map (`.scm`, `.scx`, or `.chk`) or a local `.rep` containing the matching map. Give each run a **new output directory**. The directory will contain `game.rep` and `events.txt`. The four-pool run also writes its frame-by-frame command log. Pass `--install "/path/to/StarCraft"` to use an installation outside `/Applications/StarCraft`.

## Fighting Spirit 1.4

Terran spawns bottom right. Zerg or Protoss spawns top left. A replay containing Fighting Spirit 1.4 works as the map input regardless of who played the original match.

```sh
python3 scenarios/run.py nine-pool "/path/to/Fighting Spirit 1.4.scx" artifacts/depot-scout --scout depot
python3 scenarios/run.py nine-pool "/path/to/Fighting Spirit 1.4.scx" artifacts/12-scout --scout 12
python3 scenarios/run.py tank-expand "/path/to/Fighting Spirit 1.4.scx" artifacts/dragoon
```

In the 9 Pool comparison, the first SCV scouts top right, then cross-spawn. The Barracks builder checks bottom left. Zerg sends six Zerglings straight toward Terran. The scout and visibility events in each log identify which SCV saw the attack. In the tank expand, a 12-supply SCV sees the outbound Dragoon. Terran builds a Bunker with the staged SCV, loads two Marines, and starts the natural Command Center. The replay ends 12 frames after the Bunker first takes damage.

## ASL 22 four-pool

A four-Drone Spawning Pool faces an 11-supply Barracks. On each route the replay ends when the first Zergling crosses the defender's entrance. Supply your local copy of an ASL 22 tournament map. [Map pack source](https://910map.tistory.com/247)

```sh
python3 scenarios/run.py four-pool "/path/to/Odyssey.scx" artifacts/odyssey --zerg-slot 0 --terran-slot 1
```

The [spawn list](asl-four-pool/entrances.json) gives each map's slot numbers, clock positions, and entrance coordinates. [Reference results](asl-four-pool/expected.json) give the arrival frame and fingerprints for all 58 routes. One replay frame is 42 milliseconds on the Fastest clock.
