// Usage: node web/check.mjs http://127.0.0.1:8080 /path/to/graphics.gz /path/to/game.rep [another.rep ...]
// Requires Playwright with Chromium installed. Inputs are supplied by the tester.
import {strict as assert} from "node:assert";
import {createRequire} from "node:module";
import {resolve} from "node:path";
const require = createRequire(import.meta.url);
const {chromium} = require(process.env.PLAYWRIGHT_PATH || "playwright");
const [url, pack, ...games] = process.argv.slice(2);
if (!games.length) throw new Error("Supply a viewer URL, personal graphics pack and replay");
const hdFolder = process.env.HD_FOLDER;
const browser = await chromium.launch({
  channel:process.env.CHROME_CHANNEL || undefined,
  args:hdFolder ? ["--use-angle=swiftshader","--enable-unsafe-swiftshader"] : [],
});
try {
  const page = await browser.newPage();
  const problems = [], requests = [];
  page.on("pageerror", error => problems.push(error.message));
  page.context().on("request", r => requests.push([r.method(),r.url()]));
  await page.goto(url);
  await page.locator("#assets").setInputFiles(resolve(pack));
  await page.locator("#replay").setInputFiles({name:"invalid.rep",mimeType:"application/octet-stream",buffer:Buffer.from("invalid replay")});
  await page.waitForFunction(() => !/Opening|Choose a game/.test(document.querySelector("#status").textContent));
  assert(await page.locator("#play").isDisabled());
  for (const game of games) {
    await page.locator("#replay").setInputFiles(resolve(game));
    await page.waitForFunction(() => !document.querySelector("#play").disabled);
    assert.equal(await page.locator("#vision option").count() >= 3, true);
    const distinct = await page.locator("#game").evaluate(c => {
      const {data} = c.getContext("2d").getImageData(0,0,c.width,c.height);
      return new Set(new Uint32Array(data.buffer)).size;
    });
    assert(distinct > 25, "the opening frame should contain real map and unit pixels");
    if (hdFolder && game === games[0]) {
      const signature = () => page.locator("#game").evaluate(async c => {
        const {data} = c.getContext("2d").getImageData(0,0,c.width,c.height);
        const hash = await crypto.subtle.digest("SHA-256", data);
        return {hash:Array.from(new Uint8Array(hash)).join("."),colors:new Set(new Uint32Array(data.buffer)).size};
      });
      const classic = await signature();
      await page.locator("#hd-files").setInputFiles(resolve(hdFolder));
      await page.waitForFunction(() => !document.querySelector("#hd-status").textContent.includes("Reading Remastered"));
      assert.equal(await page.locator("#graphics").inputValue(),"remastered",await page.locator("#hd-status").textContent());
      const hd = await signature();
      assert(hd.colors > classic.colors * 2, "HD should draw the original full-color textures");
      assert.notEqual(hd.hash,classic.hash);
      await page.locator("#graphics").selectOption("classic");
      assert.deepEqual(await signature(),classic);
      await page.locator("#graphics").selectOption("remastered");
      assert.deepEqual(await signature(),hd);
      console.log("HD2 / Classic toggle verified · "+hd.colors+" HD colors at the opening");
    } else if (hdFolder) {
      await page.waitForFunction(() => document.querySelector("#hd-status").textContent.includes("different replay"));
      assert.equal(await page.locator("#graphics").inputValue(),"classic");
    }
    await page.locator("#play").click();
    await page.waitForFunction(()=>Number(document.querySelector("#timeline").value)>2);
    await page.locator("#timeline").evaluate(el=>{
      el.value = Math.min(250,Number(el.max)-5);
      el.dispatchEvent(new Event("input"));
    });
    await page.waitForFunction(()=>Number(document.querySelector("#timeline").value)>Math.min(250,Number(document.querySelector("#timeline").max)-5));
    await page.locator("#play").click();
    await page.locator("#vision").selectOption({index:1});
    await page.locator("#fit").click();
    assert(await page.locator("#minimap").isVisible());
    console.log((await page.locator("#status").textContent()) + " · " + distinct + " opening colors");
  }
  assert.deepEqual(problems,[]);
  const origin = new URL(url).origin;
  const viewerFiles = new Set(["","index.html","viewer.css","viewer.js","decode-worker.js","player.js","engine.mjs","engine.wasm","decoder.wasm","wasm_exec.js","unit-names.json","hd-renderer.js","favicon.ico"]);
  for (const [method,path] of requests) {
    const u = new URL(path);
    assert.equal(method,"GET");
    assert.equal(u.origin,origin);
    assert(viewerFiles.has(u.pathname.split("/").pop()),"unexpected network request: "+u.pathname);
  }
} finally {
  await browser.close();
}
