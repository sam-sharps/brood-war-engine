import {createReplayPlayer} from "./player.js";

const get = id => document.getElementById(id);
const status = get("status"), canvas = get("game"), map = get("minimap"), timeline = get("timeline");
const mapContext = map.getContext("2d");
let player, assetFile, replayFile, decoder, revision = 0, terrain, terrainImage, scrubbing = false;

const graphics = get("graphics"), hdStatus = get("hd-status");
let hdTurn = 0, loadedFile;

function hdError(error) {
  graphics.value = "classic";
  graphics.options[1].disabled = true;
  hdStatus.textContent = "Using Classic. " + (error.message || String(error));
}

async function openHd() {
  const request = ++hdTurn;
  const files = get("hd-files").files;
  if (!player?.state || !loadedFile || !files.length) return;
  graphics.options[1].disabled = true;
  graphics.value = "classic";
  player.setGraphics("classic");
  hdStatus.textContent = "Reading Remastered artwork…";
  try {
    const digest = await crypto.subtle.digest("SHA-256", await loadedFile.arrayBuffer());
    const hash = Array.from(new Uint8Array(digest), n=>n.toString(16).padStart(2,"0")).join("");
    if (request !== hdTurn) return;
    if (!await player.installHd(files,hash) || request !== hdTurn) return;
    graphics.options[1].disabled = false;
    hdStatus.textContent = "Remastered artwork loaded.";
    player.setGraphics("remastered");
    graphics.value = player.graphics;
  } catch (error) { if (request === hdTurn) hdError(error); }
}

get("hd-files").onchange = openHd;
graphics.onchange = () => {
  if (player?.state) {
    player.setGraphics(graphics.value);
    graphics.value = player.graphics;
  }
};

function controls(enabled) {
  for (const control of get("controls").querySelectorAll("button,input,select")) control.disabled = !enabled;
}
controls(false);

function showTime(frame) {
  const seconds = Math.floor(frame * 0.042);
  return Math.floor(seconds / 60) + ":" + String(seconds % 60).padStart(2, "0");
}

function drawMinimap(state) {
  const w = state.mapWidth / 32, h = state.mapHeight / 32;
  if (terrain !== state.terrain) {
    terrain = state.terrain;
    map.width = w;
    map.height = h;
    terrainImage = mapContext.createImageData(w,h);
  }
  terrainImage.data.set(terrain);
  if (state.fog) {
    for (let i=0; i<state.fog.length; i++) {
      const factor = (255 - state.fog[i])/255;
      for (let c=0; c<3; c++) terrainImage.data[i*4+c] *= factor;
    }
  }
  mapContext.putImageData(terrainImage,0,0);
  for (const unit of state.units) {
    const x = Math.floor(unit.x/32), y = Math.floor(unit.y/32);
    if (unit.owner >= 8 && (!unit.isResource || (state.fog && state.fog[y*w+x] === 255))) continue;
    mapContext.fillStyle = state.players.find(p=>p.slot===unit.owner)?.minimapColor || "#62d0bd";
    mapContext.fillRect(x,y,unit.isBuilding?3:1,unit.isBuilding?2:1);
  }
  const v = state.view;
  mapContext.strokeStyle="#fff";
  mapContext.strokeRect(v.x/32+.5,v.y/32+.5,Math.max(1,v.width/32-1),Math.max(1,v.height/32-1));
  map.hidden=false;
}

function onState(state) {
  get("play").textContent = state.playing ? "Pause" : "Play";
  get("time").textContent = showTime(state.frame) + " / " + showTime(state.endFrame);
  if (!scrubbing) timeline.value = state.frame;
  get("hud").textContent = state.players.map(p =>
    (p.name || p.race) + "  ·  " + p.minerals + " minerals  ·  " + p.gas + " gas  ·  " + p.supplyUsed + "/" + p.supplyCap
  ).join("\n");
  const units = state.units.filter(unit => state.selected.includes(unit.id));
  get("selection").hidden = units.length === 0;
  get("selection").textContent = units.map(u=>u.name + "  " + u.hp + "/" + u.maxHp).join("\n");
  drawMinimap(state);
}
function fail(error) {
  status.textContent = error.message || String(error);
}

function decode(file) {
  return new Promise((resolve, reject) => {
    const worker = new Worker("./decode-worker.js");
    decoder = {cancel() { worker.terminate(); reject(new Error("Replay selection changed")); }};
    worker.onerror = event => { worker.terminate(); reject(new Error(event.message)); };
    worker.onmessage = ({data}) => {
      worker.terminate();
      if (data.error) reject(new Error(data.error));
      else resolve(data);
    };
    worker.postMessage(file);
  });
}
async function open() {
  const turn = ++revision;
  ++hdTurn;
  decoder?.cancel();
  decoder = null;
  const chosenPack = get("assets").files[0];
  if (!chosenPack || !replayFile) return;
  status.textContent = "Opening " + replayFile.name + "…";
  controls(false);
  scrubbing = false;
  player?.setScrubbing(false);
  try {
    if (assetFile !== chosenPack) {
      player?.destroy();
      player = null;
      assetFile = null;
      const next = await createReplayPlayer(canvas, {assetFile:chosenPack, onState, onError:fail, onHdError:hdError});
      if (turn !== revision) { next.destroy(); return; }
      player = next;
      assetFile = chosenPack;
    }
    const record = await decode(replayFile);
    if (turn !== revision) return;
    graphics.value = "classic";
    graphics.options[1].disabled = true;
    hdStatus.textContent = "Optional: choose the HD folder prepared for this replay.";
    const state = await player.load(record.bytes, record.players);
    if (turn !== revision) return;
    const vision = get("vision");
    vision.replaceChildren(new Option("All players","-1"), ...state.players.map(p=>new Option(p.name || p.race,p.slot)));
    timeline.max = state.endFrame;
    timeline.value = state.frame;
    player.setSpeed(Number(get("speed").value));
    status.textContent = record.map + "  ·  " + replayFile.name;
    loadedFile = replayFile;
    controls(true);
    openHd();
    canvas.focus({preventScroll:true});
  } catch (error) {
    if (turn === revision) {
      fail(error);
      controls(Boolean(player?.state));
    }
  }
}
get("assets").addEventListener("change", open);
get("replay").addEventListener("change", () => { replayFile = get("replay").files[0]; open(); });
document.addEventListener("dragover", event => event.preventDefault());
document.addEventListener("drop", event => {
  event.preventDefault();
  const file = Array.from(event.dataTransfer.files).find(f=>f.name.toLowerCase().endsWith(".rep"));
  if (file) { replayFile = file; open(); }
});
function togglePlay() {
  if (player?.state?.playing) player.pause();
  else player?.play();
}
get("play").onclick = togglePlay;
get("speed").onchange = e => player?.setSpeed(Number(e.target.value));
get("vision").onchange = e => player?.setVision(Number(e.target.value));
get("fit").onclick = () => {
  const s = player?.state;
  if (s) player.setZoom(Math.min(canvas.clientWidth/s.mapWidth, canvas.clientHeight/s.mapHeight));
};
function fullscreen() {
  (document.fullscreenElement ? document.exitFullscreen() : get("viewer").requestFullscreen()).catch(fail);
}
get("fullscreen").onclick = fullscreen;
timeline.onpointerdown = e => { scrubbing=true; player?.setScrubbing(true); timeline.setPointerCapture(e.pointerId); };
timeline.oninput = () => player?.seek(Number(timeline.value)).catch(fail);
timeline.onlostpointercapture = () => { scrubbing=false; player?.setScrubbing(false); };
function mapPoint(e) {
  const s = player?.state;
  if (!s) return;
  const box = map.getBoundingClientRect();
  player.center((e.clientX-box.left)/box.width*s.mapWidth,(e.clientY-box.top)/box.height*s.mapHeight);
}
map.onpointerdown = e=>{ map.setPointerCapture(e.pointerId); mapPoint(e); };
map.onpointermove = e=>{ if (map.hasPointerCapture(e.pointerId)) mapPoint(e); };
document.addEventListener("keydown", e => {
  if (!player?.state || e.target.closest("input,select,textarea,button") || e.repeat) return;
  if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase()==="f") { e.preventDefault(); fullscreen(); }
  else if (e.code==="Space") { e.preventDefault(); togglePlay(); }
});
