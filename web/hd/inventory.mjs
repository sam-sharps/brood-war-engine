// Inventory every rendered animation frame in each replay, including transient
// effects, with observer vision so either player perspective shares the bundle.
import {readFileSync, writeFileSync} from "node:fs";
import {join, resolve} from "node:path";
import {pathToFileURL} from "node:url";
import {gunzipSync} from "node:zlib";

const [engineDirectory, pack, output, ...replays] = process.argv.slice(2);
if (!replays.length) throw new Error("Usage: node collect-hd.mjs ENGINE GRAPHICS.GZ OUTPUT.json REPLAY...");
const root = resolve(engineDirectory);
const {default: create} = await import(pathToFileURL(join(root, "engine.mjs")));
const engine = await create();
function check(ptr) {
  if (!ptr) throw new Error(engine.UTF8ToString(engine._engine_error()));
  return ptr;
}
function mount(bytes) {
  const ptr = check(engine._malloc(bytes.length));
  engine.HEAPU8.set(bytes, ptr);
  return ptr;
}
const assets = gunzipSync(readFileSync(pack));
check(engine._install_assets(mount(assets), assets.length));
const ids = new Map();
for (const file of replays) {
  const replay = readFileSync(file), ptr = mount(replay);
  check(engine._open_replay(ptr, replay.length));
  engine._free(ptr);
  const state = JSON.parse(engine.UTF8ToString(check(engine._engine_state())));
  for (let frame = 0; frame <= state.endFrame; ++frame) {
    if (frame) check(engine._advance_toward(frame, 1));
    const p = check(engine._hd_scene(0, 0, state.mapWidth, state.mapHeight, 0));
    const words = new Int32Array(engine.HEAPU8.buffer, p);
    for (let i = 0; i < words[4]; ++i) {
      const k = 5 + i * 8;
      const key = [words[k], words[k + 6], words[k + 7]].join(".");
      if (!ids.has(key)) ids.set(key, new Set());
      ids.get(key).add(words[k + 1]);
    }
  }
}
writeFileSync(output, JSON.stringify(Object.fromEntries([...ids].sort().map(([k,v]) => [k,[...v].sort((a,b)=>a-b)]))));
console.log(ids.size + " image/color/modifier groups in " + replays.length + " replays");
