// SC:R HD2 (two texels per world pixel). OpenBW supplies iscript frames,
// depth order, flips, creep and live sight; WebGL only composites the artwork.

const vertex = `
attribute vec2 position;
attribute vec2 uv;
attribute float fogMode;
uniform vec4 view;
varying vec2 texcoord, world;
varying float fog;
void main() {
  vec2 pos = (position - view.xy) / view.zw;
  gl_Position = vec4(pos * vec2(2., -2.) + vec2(-1., 1.), 0., 1.);
  texcoord = uv; world = position; fog = fogMode;
}`;
const fragment = `
precision highp float;
varying vec2 texcoord, world;
varying float fog;
uniform vec2 mapSize;
uniform sampler2D art, vision;
void main() {
  vec4 c = texture2D(art, texcoord);
  vec2 light = texture2D(vision, world/mapSize).rg;
  if (fog > 1.5) c.a *= light.g;
  else if (fog > .5) c.rgb *= light.r;
  gl_FragColor = vec4(c.rgb*c.a,c.a);
}`;

function program(gl) {
  function shader(kind, text) {
    const s = gl.createShader(kind);
    gl.shaderSource(s, text); gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
    return s;
  }
  const p = gl.createProgram(), vs = shader(gl.VERTEX_SHADER,vertex), fs = shader(gl.FRAGMENT_SHADER,fragment);
  gl.attachShader(p,vs); gl.attachShader(p,fs); gl.linkProgram(p);
  gl.deleteShader(vs); gl.deleteShader(fs);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  return p;
}

// Only the exact replay's prepared directory is accepted. Read the user's
// chosen File objects directly; texture page names are never used as URLs.
export async function createHdRenderer(files, replayHash) {
  const byName = new Map();
  for (const file of files) {
    if (file.webkitRelativePath && file.webkitRelativePath.split("/").length !== 2) continue;
    byName.set(file.name, file);
  }
  function get(name) {
    const file = byName.get(name);
    if (!file) throw new Error("Missing Remastered file: " + name);
    return file;
  }
  const manifest = JSON.parse(await get("replay.json").text());
  if (manifest.format !== "brood-war-hd2-v1") throw new Error("Unrecognized Remastered artwork folder");
  if (manifest.replaySHA256 !== replayHash) throw new Error("The artwork folder was prepared for a different replay");
  const canvas = document.createElement("canvas");
  const gl = canvas.getContext("webgl", {alpha:false, antialias:false, depth:false, stencil:false});
  if (!gl) throw new Error("Remastered graphics need WebGL on this device");
  const textures = [];
  function texture() {
    const t = gl.createTexture();
    textures.push(t);
    gl.bindTexture(gl.TEXTURE_2D,t);
    gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_S,gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_T,gl.CLAMP_TO_EDGE);
    return t;
  }
  function dispose() {
    for (const t of textures) gl.deleteTexture(t);
    gl.getExtension("WEBGL_lose_context")?.loseContext();
  }
  try {
    const [terrain,sprites] = await Promise.all(["terrain.json","sprites.json"].map(async n => JSON.parse(await get(n).text())));
    const pages = [];
    const groups = [terrain.pages,sprites.pages];
    // File handles stay local; decode and upload one bitmap at a time.
    for (const names of groups) {
      const group = [];
      for (const name of names) {
        const blob = get(name);
        const bitmap = await createImageBitmap(blob, {premultiplyAlpha:"none"});
        const t = texture();
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,bitmap);
        group.push({texture:t,w:bitmap.width,h:bitmap.height});
        bitmap.close();
        if (gl.getError() !== gl.NO_ERROR) throw new Error("Not enough GPU texture space for this replay’s artwork");
      }
      pages.push(group);
    }
    const p = program(gl), buffer = gl.createBuffer();
    gl.useProgram(p);
    gl.bindBuffer(gl.ARRAY_BUFFER,buffer);
    for (const [name,n,offset] of [["position",2,0],["uv",2,8],["fogMode",1,16]]) {
      const loc = gl.getAttribLocation(p,name);
      gl.enableVertexAttribArray(loc); gl.vertexAttribPointer(loc,n,gl.FLOAT,false,20,offset);
    }
    const uView = gl.getUniformLocation(p,"view"), uMap = gl.getUniformLocation(p,"mapSize");
    gl.uniform1i(gl.getUniformLocation(p,"art"),0);
    gl.uniform1i(gl.getUniformLocation(p,"vision"),1);
    gl.activeTexture(gl.TEXTURE1);
    texture();
    gl.activeTexture(gl.TEXTURE0);
    gl.enable(gl.BLEND); gl.blendFunc(gl.ONE,gl.ONE_MINUS_SRC_ALPHA);
    let fogBytes, vertices = new Float32Array(32768);
    return {
      destroy:dispose,
      draw(engine,g,w,h,state,vision) {
        const ptr = engine._hd_scene(g.x,g.y,g.width,g.height,1);
        if (!ptr) throw new Error(engine.UTF8ToString(engine._engine_error()));
        const fogPtr = vision < 0 ? 0 : engine._minimap_fog();
        const scene = new Int32Array(engine.HEAPU8.buffer,ptr);
        const [tx,ty,cols,rows,count] = scene;
        if (canvas.width !== w || canvas.height !== h) { canvas.width=w; canvas.height=h; }
        if (gl.isContextLost()) throw new Error("Remastered graphics context was lost");
        gl.viewport(0,0,w,h);
        gl.clearColor(0,0,0,1); gl.clear(gl.COLOR_BUFFER_BIT);
        gl.uniform4f(uView,g.x,g.y,g.width,g.height);
        gl.uniform2f(uMap,state.mapWidth,state.mapHeight);
        const n = state.mapWidth * state.mapHeight / 1024;
        if (!fogBytes || fogBytes.length !== n*4) fogBytes = new Uint8Array(n*4);
        for (let i=0;i<n;++i) {
          const sample = vision < 0 ? 0 : engine.HEAPU8[fogPtr+i];
          fogBytes[i*4] = sample === 0 ? 255 : sample === 128 ? 148 : 0;
          fogBytes[i*4+1] = sample === 0 ? 255 : 0;
        }
        gl.activeTexture(gl.TEXTURE1);
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,state.mapWidth/32,state.mapHeight/32,0,gl.RGBA,gl.UNSIGNED_BYTE,fogBytes);
        gl.activeTexture(gl.TEXTURE0);
        let used = 0, page;
        function flush() {
          if (!used) return;
          gl.bindTexture(gl.TEXTURE_2D,page.texture);
          gl.bufferData(gl.ARRAY_BUFFER,vertices.subarray(0,used),gl.STREAM_DRAW);
          gl.drawArrays(gl.TRIANGLES,0,used/5);
          used=0;
        }
        function quad(sheet,x,y,worldW,worldH,sx,sy,sw,sh,flip,fog) {
          if (page !== sheet) { flush(); page=sheet; }
          if (used+30 > vertices.length) flush();
          // Clamp sampler taps to texel centers so adjacent atlas entries never bleed.
          const u0=(sx+.5)/sheet.w, u1=(sx+sw-.5)/sheet.w, v0=(sy+.5)/sheet.h, v1=(sy+sh-.5)/sheet.h;
          const l=flip?u1:u0, r=flip?u0:u1, xx=x+worldW, yy=y+worldH;
          vertices.set([x,y,l,v0,fog, xx,y,r,v0,fog, x,yy,l,v1,fog,
                        x,yy,l,v1,fog, xx,y,r,v0,fog, xx,yy,r,v1,fog],used);
          used+=30;
        }
        // Terrain tiles never overlap within a pass. Group by atlas to avoid
        // switching textures for each individual tile on a zoomed-out map.
        for (const [mask,shift,lookup] of [[65535,0,terrain.tiles],[65535,16,terrain.creep]]) {
          for (let pageNo=0;pageNo<pages[0].length;pageNo++) {
            for (let i=0;i<cols*rows;i++) {
              let id=(scene[5+i]>>>shift)&mask;
              if (shift) { if (!id) continue; --id; }
              const index=lookup[id];
              if (index === undefined) throw new Error("Missing Remastered terrain frame "+id);
              if (Math.floor(index/terrain.tilesPerPage)!==pageNo) continue;
              const off=index%terrain.tilesPerPage, size=terrain.tileSize;
              quad(pages[0][pageNo],(tx+i%cols)*32,(ty+Math.floor(i/cols))*32,32,32,
                (off%terrain.columns)*size,Math.floor(off/terrain.columns)*size,size,size,false,1);
            }
          }
        }
        for (let i=0;i<count;i++) {
          const k=5+cols*rows+i*8, id=scene[k], frame=scene[k+1], flip=scene[k+4];
          const key=id+"."+scene[k+6]+"."+scene[k+7];
          const rect=sprites.groups[key]?.[frame];
          if (rect === undefined) throw new Error("Missing Remastered animation "+key+" frame "+frame);
          if (rect === null) continue;
          const [pn,sx,sy,sw,sh,ox,oy]=rect;
          const x=scene[k+2]+(flip?-ox-sw/2:ox), y=scene[k+3]+oy;
          quad(pages[1][pn],x,y,sw/2,sh/2,sx,sy,sw,sh,flip,scene[k+5]);
        }
        flush();
        return canvas;
      }
    };
  } catch (error) { dispose(); throw error; }
}
