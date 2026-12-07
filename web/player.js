// The adapter owns the canvas. Toolbar, game list and minimap consume onState.
import createEngine from "./engine.mjs";

const files = name => new URL(name, import.meta.url);
const bound = (v, min, max) => Math.min(max, Math.max(min, v));
const panPixelsPerSecond = 1000;
const nextPaint = () => new Promise(resolve => requestAnimationFrame(resolve));
export async function createReplayPlayer(canvas, {assetFile, onState = () => {}, onError = () => {}, onHdError = () => {}} = {}) {
  const [engine, bytes, names] = await Promise.all([
    createEngine(),
    new Response(assetFile.stream().pipeThrough(new DecompressionStream("gzip"))).arrayBuffer().then(buffer => new Uint8Array(buffer)),
    fetch(files("unit-names.json")).then(response => {
      if (!response.ok) throw new Error("Missing unit name table");
      return response.json();
    }),
  ]);
  const checked = result => {
    if (!result) throw new Error(engine.UTF8ToString(engine._engine_error()) || "Replay engine error");
    return result;
  };
  function copy(data) {
    const ptr = engine._malloc(data.length);
    if (!ptr) throw new Error("Insufficient browser memory for replay");
    engine.HEAPU8.set(data, ptr);
    return ptr;
  }
  const assets = copy(bytes);
  checked(engine._install_assets(assets, bytes.length));

  const context = canvas.getContext("2d", {alpha: false});
  if (!context) throw new Error("This browser could not initialize the replay canvas");
  if (canvas.tabIndex < 0) canvas.tabIndex = 0;
  canvas.style.touchAction = "none";
  const lifetime = new AbortController();
  const keys = new Set();
  let raf, pointer, drag, pixels, data, image, snapshot, ready = false, destroyed = false;
  let centerX = 0, centerY = 0, zoom = 1, playing = false, speed = 1, selected = [], vision = -1;
  let sequence = 0, seekToken = 0, seeking = false, scrubbing = false, clock = 0, lastTick = 0;
  let geometry, dirty = true, needsRead = true, notify = true;
  let playerNames = new Map(), terrain, hd;
  let hdActive = false, hdRequest = 0;
  function dropHd() {
    ++hdRequest;
    hdActive = false;
    hd?.destroy();
    hd = null;
  }


  function read() {
    data = JSON.parse(engine.UTF8ToString(checked(engine._engine_state())));
    for (const player of data.players) player.name = playerNames.get(player.slot) || player.name || player.race;
    data.units = data.units.map(([id,type,owner,x,y,hp,maxHp,left,top,right,bottom,building,resource,completed,kills,resources,remainingBuildFrames,armor,order,placementWidth,placementHeight,occupantTypes]) =>
      ({id,type,name:names[type] || `Unit ${type}`,owner,x,y,hp,maxHp,left,top,right,bottom,
        isBuilding:Boolean(building),isResource:Boolean(resource),completed:Boolean(completed),kills,resources,remainingBuildFrames,armor,order,placementWidth,placementHeight,
        occupants:occupantTypes?.map(t => names[t] || `Unit ${t}`)}));
    if (selected.length) {
      const visible = new Set(data.units.map(u => u.id));
      selected = selected.filter(id => visible.has(id));
    }
    if (vision >= 0) {
      const size = (data.mapWidth / 32) * (data.mapHeight / 32);
      const ptr = engine._minimap_fog();
      data.fog = engine.HEAPU8.slice(ptr,ptr+size);
    } else data.fog = null;
    needsRead = false;
  }

  function layout() {
    const cssWidth = Math.max(1, canvas.clientWidth);
    const cssHeight = Math.max(1, canvas.clientHeight);
    const full = Math.min(cssWidth/data.mapWidth, cssHeight/data.mapHeight);
    zoom = bound(zoom, Math.min(full, 1), 6);
    const width = Math.min(data.mapWidth, Math.max(1, Math.round(cssWidth / zoom)));
    const height = Math.min(data.mapHeight, Math.max(1, Math.round(cssHeight / zoom)));
    const x = bound(Math.round(centerX - width/2), 0, data.mapWidth-width);
    const y = bound(Math.round(centerY - height/2), 0, data.mapHeight-height);
    centerX = x + width/2;
    centerY = y + height/2;
    const dx = (cssWidth-width*zoom)/2;
    const dy = (cssHeight-height*zoom)/2;
    return {x,y,width,height,zoom,dx,dy,cssWidth,cssHeight};
  }

  function draw() {
    const g = geometry = layout();
    // The game's source art is indexed at one texel per world pixel. Cap the
    // displayed buffer on wide screens, while keeping all hit testing in CSS/world coordinates.
    const ratio = hdActive
      ? Math.min(window.devicePixelRatio || 1, 2, 3200/g.cssWidth, 2000/g.cssHeight)
      : Math.min(1, 1600/g.cssWidth, 1000/g.cssHeight);
    const cw = Math.max(1, Math.round(g.cssWidth*ratio)), ch = Math.max(1, Math.round(g.cssHeight*ratio));
    if (canvas.width !== cw || canvas.height !== ch) { canvas.width = cw; canvas.height = ch; }
    const w = Math.max(1, Math.min(cw, Math.round(g.width*zoom*ratio)));
    const h = Math.max(1, Math.min(ch, Math.round(g.height*zoom*ratio)));
    const dx = Math.round((cw-w)/2), dy = Math.round((ch-h)/2);
    context.resetTransform();
    if (w < cw || h < ch) {
      context.fillStyle = "#0b1010";
      context.fillRect(0,0,cw,ch);
    }
    if (hdActive) {
      try {
        context.drawImage(hd.draw(engine,g,w,h,data,vision),dx,dy);
      } catch (error) {
        dropHd();
        onHdError(error);
        return draw();
      }
    } else {
      const ptr = checked(engine._draw_view(g.x,g.y,g.width,g.height,w,h));
      if (!pixels || image.width !== w || image.height !== h) {
        image = context.createImageData(w,h);
        pixels = image.data;
      }
      pixels.set(engine.HEAPU8.subarray(ptr,ptr+w*h*4));
      context.putImageData(image,dx,dy);
    }
    context.setTransform(w/g.width,0,0,h/g.height,dx-g.x*w/g.width,dy-g.y*h/g.height);
    context.lineWidth = Math.max(1, 1.4/(zoom*ratio));
    context.strokeStyle = "#71ff72";
    for (const id of selected) {
      const u = data.units.find(unit => unit.id === id);
      if (!u) continue;
      const radius = bound((u.right-u.left)/2,8,64);
      const cy = u.y+Math.min(12,radius/2);
      const clipFog = data.fog && u.owner !== vision;
      if (clipFog) {
        // A ring belongs to the observer UI. Clip its stroke too, so selecting
        // the visible tip of a building cannot outline it in the black shroud.
        context.save();
        context.beginPath();
        const columns = data.mapWidth / 32, rows = data.mapHeight / 32;
        const padding = context.lineWidth;
        const x0 = Math.max(0, Math.floor((u.x-radius-padding)/32));
        const y0 = Math.max(0, Math.floor((cy-radius*.4-padding)/32));
        const x1 = Math.min(columns-1, Math.floor((u.x+radius+padding)/32));
        const y1 = Math.min(rows-1, Math.floor((cy+radius*.4+padding)/32));
        for (let y=y0; y<=y1; ++y) for (let x=x0; x<=x1; ++x) {
          const fog = data.fog[y*columns+x];
          if (fog === 0 || (u.owner === 11 && u.isResource && fog < 255)) context.rect(x*32,y*32,32,32);
        }
        context.clip();
      }
      context.beginPath();
      context.ellipse(u.x,cy,radius,radius*.4,0,0,2*Math.PI);
      context.stroke();
      if (clipFog) context.restore();
    }
    if (drag?.mode === "select" && drag.moved) {
      const {start, current} = drag;
      context.strokeRect(start.x,start.y,current.x-start.x,current.y-start.y);
    }
    context.resetTransform();
    dirty = false;
  }

  function update() {
    if (!ready || destroyed) return snapshot;
    if (needsRead) read();
    if (dirty) draw();
    if (notify) {
      const {x,y,width,height} = geometry;
      snapshot = {...data,terrain,playing,speed,view:{x,y,width,height,zoom},selected:[...selected]};
      notify = false;
      onState(snapshot);
    }
    return snapshot;
  }

  function camera(x, y) {
    centerX = x;
    centerY = y;
    dirty = notify = true;
  }

  function tick(t) {
    if (destroyed) return;
    const dt = Math.min(120, Math.max(0,t-(lastTick || t)));
    lastTick = t;
    if (ready) {
      try {
        let dx = Number(keys.has("ArrowRight")) - Number(keys.has("ArrowLeft"));
        let dy = Number(keys.has("ArrowDown")) - Number(keys.has("ArrowUp"));
        if (pointer && !drag && !pointer.buttons && (document.fullscreenElement?.contains(canvas) || canvas.closest(".pseudo-fullscreen"))) {
          if (pointer.x <= 12) dx = -1;
          if (pointer.x >= canvas.clientWidth-12) dx = 1;
          if (pointer.y <= 12) dy = -1;
          if (pointer.y >= canvas.clientHeight-12) dy = 1;
        }
        if (dx || dy) {
          const distance = panPixelsPerSecond * dt / (1000 * zoom);
          camera(centerX + dx * distance, centerY + dy * distance);
        }
        if (playing && !seeking && !scrubbing) {
          clock += dt * speed;
          const steps = Math.floor(clock/42);
          if (steps) {
            clock -= steps * 42;
            const target = Math.min(data.endFrame, engine._engine_frame()+steps);
            checked(engine._advance_toward(target,steps));
            if (engine._engine_frame() >= data.endFrame) playing = false;
            needsRead = dirty = notify = true;
          }
        }
        update();
      } catch (error) {
        ready = playing = false;
        onError(error);
      }
    }
    raf = requestAnimationFrame(tick);
  }

  function cursor(event) {
    const rect = canvas.getBoundingClientRect();
    return {x:event.clientX-rect.left,y:event.clientY-rect.top};
  }
  function world(point) {
    const g = geometry;
    return {x:g.x+(point.x-g.dx)/g.zoom, y:g.y+(point.y-g.dy)/g.zoom};
  }
  function selectAt(start, end, box, additive, allOfType = false) {
    function overlaps(u, left, top, right, bottom, pad = 0) {
      if (vision >= 0 && u.owner !== vision && engine._visible_unit_hit) {
        return engine._visible_unit_hit(u.id, Math.floor(left), Math.floor(top),
          Math.floor(right) + 1, Math.floor(bottom) + 1);
      }
      return u.right >= left-pad && u.left <= right+pad && u.bottom >= top-pad && u.top <= bottom+pad;
    }
    let matches;
    if (box) {
      const x0 = Math.min(start.x,end.x), x1 = Math.max(start.x,end.x);
      const y0 = Math.min(start.y,end.y), y1 = Math.max(start.y,end.y);
      matches = data.units.filter(u => overlaps(u, x0, y0, x1, y1));
      const troops = matches.filter(u => u.owner < 8 && !u.isBuilding && !u.isResource);
      const buildings = matches.filter(u => u.isBuilding && !u.isResource);
      if (troops.length) matches = troops;
      else if (buildings.length) matches = buildings;
      const x = (x0+x1)/2, y = (y0+y1)/2;
      matches.sort((a,b) => Math.hypot(a.x-x,a.y-y)-Math.hypot(b.x-x,b.y-y) || a.id-b.id);
    } else {
      const pad = 3 / zoom;
      matches = data.units.filter(u => overlaps(u, end.x, end.y, end.x, end.y, pad));
      matches.sort((a,b) => (a.right-a.left)*(a.bottom-a.top)-(b.right-b.left)*(b.bottom-b.top) ||
        Math.hypot(a.x-end.x,a.y-end.y)-Math.hypot(b.x-end.x,b.y-end.y));
      const hit = matches[0];
      if (hit && allOfType) {
        const g = geometry;
        matches = data.units.filter(u => u.type === hit.type && u.owner === hit.owner &&
          overlaps(u, g.x, g.y, g.x+g.width-1, g.y+g.height-1));
        matches.sort((a,b) => Math.hypot(a.x-hit.x,a.y-hit.y)-Math.hypot(b.x-hit.x,b.y-hit.y) || a.id-b.id);
      } else matches = matches.slice(0,1);
    }
    const ids = new Set(additive ? selected : []);
    for (const u of matches) {
      if (additive && !box && !allOfType && ids.has(u.id)) ids.delete(u.id);
      else if (ids.size < 12) ids.add(u.id);
    }
    selected = [...ids];
    dirty = notify = true;
  }
  function listen(target,name,fn,options = {}) {
    target.addEventListener(name,fn,{...options,signal:lifetime.signal});
  }
  listen(canvas,"contextmenu",event => event.preventDefault());
  listen(canvas,"pointerdown",event => {
    if (!ready || drag) return;
    event.preventDefault();
    canvas.focus({preventScroll:true});
    canvas.setPointerCapture(event.pointerId);
    const point = cursor(event), start = world(point);
    drag = {id:event.pointerId,start,current:start,previous:point,origin:point,moved:false,
      mode:event.button !== 0 || event.altKey || event.pointerType === "touch" ? "pan" : "select"};
  });
  listen(canvas,"pointermove",event => {
    if (!ready) return;
    pointer = {...cursor(event), buttons:event.buttons};
    if (!drag || event.pointerId !== drag.id) return;
    if (Math.hypot(pointer.x-drag.origin.x,pointer.y-drag.origin.y)>3) drag.moved = true;
    drag.current = world(pointer);
    if (drag.mode === "pan") camera(centerX+(drag.previous.x-pointer.x)/zoom,centerY+(drag.previous.y-pointer.y)/zoom);
    else dirty = true;
    drag.previous = pointer;
  });
  listen(canvas,"pointerup",event => {
    if (!ready || drag?.id !== event.pointerId) return;
    if (drag.mode === "select" || (!drag.moved && event.pointerType === "touch"))
      selectAt(drag.start,world(cursor(event)),drag.moved,event.shiftKey,event.ctrlKey);
    drag = null;
    pointer = event.pointerType === "touch" ? null : {...cursor(event),buttons:0};
    dirty = true;
  });
  listen(canvas,"dblclick",event => {
    if (!ready || event.button !== 0) return;
    const at = world(cursor(event)); selectAt(at,at,false,event.shiftKey,true);
  });
  {
    // Full-screen controls float over the canvas. Keep tracking motion even over its HUD.
    listen(document,"pointermove",event => {
      if (!document.fullscreenElement?.contains(canvas) && !canvas.closest(".pseudo-fullscreen")) return;
      pointer = event.pointerType === "touch" ? null : {...cursor(event),buttons:event.buttons};
    });
    listen(document,"pointerout",event => { if (!event.relatedTarget) pointer = null; });
    listen(window,"blur",() => { keys.clear(); pointer = null; });
  }
  listen(canvas,"pointercancel",() => { drag = pointer = null; dirty = true; });
  listen(canvas,"pointerleave",() => { pointer = null; });
  listen(canvas,"wheel",event => {
    if (!ready) return;
    event.preventDefault();
    if (!event.ctrlKey && !event.metaKey) {
      const factor = (event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? geometry.cssHeight : 1) / zoom;
      camera(centerX+event.deltaX*factor,centerY+event.deltaY*factor);
      update(); return;
    }
    const at = cursor(event), before = world(at);
    zoom *= Math.exp(-bound(event.deltaY*(event.deltaMode === 1 ? 16 : 1),-160,160)*.0027);
    geometry = layout();
    const after = world(at);
    camera(centerX+before.x-after.x,centerY+before.y-after.y);
    update();
  },{passive:false});
  const keyTarget = document;
  listen(keyTarget,"keydown",event => {
    if ((event.target.closest?.("input,select,textarea,[contenteditable=true],dialog") ||
        event.altKey || event.ctrlKey || event.metaKey)) return;
    if (event.key.startsWith("Arrow")) { event.preventDefault(); keys.add(event.key); }
  });
  listen(keyTarget,"keyup",event => keys.delete(event.key));
  listen(canvas,"blur",() => keys.clear());
  const resize = new ResizeObserver(() => { dirty = notify = true; });
  resize.observe(canvas);
  raf = requestAnimationFrame(tick);

  return {
    get state() { return snapshot; },
    get hasHd() { return Boolean(hd); },
    get graphics() { return hdActive ? "remastered" : "classic"; },
    async installHd(files, hash) {
      dropHd();
      const request = hdRequest;
      dirty = notify = true;
      update();
      const {createHdRenderer} = await import("./hd-renderer.js");
      const next = await createHdRenderer(files, hash);
      if (destroyed || request !== hdRequest) { next.destroy(); return false; }
      hd = next;
      return true;
    },
    setGraphics(mode) {
      if (mode === "remastered" && !hd) throw new Error("Choose Remastered artwork for this replay first");
      hdActive = mode === "remastered";
      dirty = notify = true;
      update();
    },
    async load(replay, namesBySlot = []) {
      dropHd();
      const token = ++sequence;
      ++seekToken;
      playerNames = new Map(namesBySlot.map(p => [p.slot, p.name]));
      snapshot = null;
      playing = ready = seeking = scrubbing = false;
      try {
        const ptr = copy(replay);
        try { checked(engine._open_replay(ptr,replay.length)); } finally { engine._free(ptr); }
        vision = -1;
        selected = [];
        read();
        const terrainPtr = checked(engine._minimap_terrain());
        terrain = engine.HEAPU8.slice(terrainPtr, terrainPtr + (data.mapWidth/32)*(data.mapHeight/32)*4);
        const start = data.units.find(u => u.type === 106) || data.units.find(u => u.owner < 8);
        centerX = start?.x ?? data.mapWidth/2; centerY = start?.y ?? data.mapHeight/2;
        zoom = 1;
        clock = 0;
        dirty = ready = notify = true;
        return update();
      } catch (error) {
        if (destroyed || sequence !== token) return null;
        throw error;
      }
    },
    async seek(value) {
      if (!ready || !Number.isFinite(value)) return null;
      const token = ++seekToken;
      const target = bound(Math.round(value),0,data.endFrame);
      seeking = true;
      clock = 0;
      try {
        do {
          checked(engine._advance_toward(target,240));
          if (engine._engine_frame() === target) break;
          await nextPaint();
          if (destroyed || token !== seekToken) return null;
        } while (true);
        needsRead = dirty = notify = true;
        return update();
      } finally { if (token === seekToken) seeking = false; }
    },
    play() {
      if (!ready || (engine._engine_frame() >= data.endFrame && !seeking)) return;
      playing = notify = true; lastTick = performance.now(); update();
    },
    pause() { playing = false; notify = true; update(); },
    setScrubbing(active) { scrubbing = active; lastTick = performance.now(); },
    setSpeed(n) { if (Number.isFinite(n) && n > 0) { speed = bound(n,.125,32); notify = true; update(); } },
    center(x,y) { if (ready && Number.isFinite(x) && Number.isFinite(y)) { camera(x,y); update(); } },
    select(ids) {
      if (!ready) return;
      const visible = new Set(data.units.map(u => u.id));
      selected = [...new Set(ids)].filter(id => visible.has(id)).slice(0,12);
      dirty = notify = true; update();
    },
    pan(dx,dy) { if (ready && Number.isFinite(dx) && Number.isFinite(dy)) { camera(centerX+dx,centerY+dy); update(); } },
    setZoom(value) {
      if (ready && Number.isFinite(value)) { zoom = value; dirty = notify = true; update(); }
    },
    setVision(slot) {
      if (!ready) return;
      vision = Number.isInteger(slot) && slot >= 0 && slot < 8 ? slot : -1;
      engine._set_vision(vision);
      needsRead = dirty = notify = true; update();
    },
    destroy() {
      if (destroyed) return;
      destroyed = true; ++sequence; ++seekToken;
      cancelAnimationFrame(raf); lifetime.abort(); resize.disconnect();
      dropHd(); engine._unload_replay(); engine._free(assets);
    }
  };
}
