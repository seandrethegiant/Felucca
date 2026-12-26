// SPDX-License-Identifier: GPL-3.0-only
// The touch page. From the repo root:  node web/test_touch.mjs [SHOTS_DIR]
// - its step edits (no browser)
// - with Playwright and build/host/touch_bridge: the page in Chrome against the firmware's own C handler
//     cc -O1 -w -Ibuild/gen -Ifirmware/hal -Ifirmware/bsp/chip -Ifirmware/bsp/boards/fm1 -Ifirmware/src \
//        -o build/host/touch_bridge tests/touch_bridge.c -lm
import { execFileSync, spawn } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync } from "node:fs";
import { createServer } from "node:http";
import { createRequire } from "node:module";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline";
import vm from "node:vm";

const ROOT = new URL("..", import.meta.url).pathname, SHOTS = process.argv[2];
let failed = 0;
const ok = (c, what, got) => { console.log(`${what.padEnd(76)} ${c ? "ok" : "FAIL " + JSON.stringify(got)}`); if (!c) failed++; };
const out = join(mkdtempSync(join(tmpdir(), "touch-")), "touch.html");
execFileSync("python3", [join(ROOT, "web/make_site.py"), "--touch", out]);
const html = readFileSync(out, "utf8");

/* ---- edits ---- */
const cut = (s, a, b) => s.slice(s.indexOf(a), s.indexOf(b));
const M = vm.runInNewContext(cut(html, "/*PROTO-BEGIN*/", "/*TOUCH-END*/") +
  "\n;({emptyStep,setLane,setLaneAcc,setNote,moveNotes,laneOn,laneAcc,noteOn,writeStep,readStep})", { setTimeout, clearTimeout, console });
{
  const e = M.emptyStep({ nudge: 8, cond: 0 });
  const k = M.setLane(e, 0, true);
  ok(k.time === 0 && k.hit === 1 && !e.hit, "a lane on an empty step; the old step is not changed", k);
  ok(M.setLane(k, 0, false).time === 2, "the last lane off: a rest");
  const n = M.setNote(e, 36); n.notes[1] = 42; n.n = 2;
  const off = M.setLane(n, 0, false);
  ok(!M.laneOn(off, 0) && M.laneOn(off, 3) && off.n === 1, "a kick held as a note goes, the hat note stays", off);
  ok(M.laneAcc(M.setLaneAcc(e, 7, true), 7), "accent on an empty lane adds the hit");
  const w = { ...k, flags: 1 }, un = M.setLaneAcc(M.setLane(w, 1, true), 0, false);
  ok(!M.laneAcc(un, 0) && M.laneAcc(un, 1), "a whole step's accent becomes each hit's own", un);
  ok(M.moveNotes(M.setNote(e, 127), 1).notes[0] === 127, "a note does not move past the range");
  const x = { ...k, nudge: 3, cond: 4 };
  ok(M.writeStep(0, 0, x)[1].slice(-2).join() === "3,4", "nudge and condition go back as they came");
  ok(M.emptyStep(x).nudge === 8 && M.emptyStep(x).cond === 0, "a cleared step has neither");
}

/* ---- the page against the firmware ---- */
const BR = join(ROOT, "build/host/touch_bridge");
let pw = null;
try { pw = createRequire(import.meta.url)("playwright"); } catch { try { pw = createRequire("/opt/npm-tools/")("playwright"); } catch { /* none */ } }
if (!pw || !existsSync(BR)) console.log("== skip the page in a browser (needs Playwright and build/host/touch_bridge)");
else {
  const fw = spawn(BR), wait = [];
  createInterface({ input: fw.stdout }).on("line", (l) => wait.shift()(l));
  const say = (l) => new Promise((r) => { wait.push(r); fw.stdin.write(l + "\n"); });
  await say("e 0 10 5"); await say("e 1 15 0"); await say("e 2 16 0"); await say("p");
  const srv = createServer((q, r) => { r.setHeader("content-type", "text/html"); r.end(html); }).listen(0);
  const b = await pw.chromium.launch({ executablePath: existsSync("/usr/bin/google-chrome") ? "/usr/bin/google-chrome" : undefined });
  const ctx = await b.newContext({ viewport: { width: 384, height: 730 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true });
  const pg = await ctx.newPage(), errs = [];
  pg.on("pageerror", (e) => errs.push(String(e)));
  let dead = false;
  await pg.exposeFunction("fwSend", (h) => (dead ? "" : say("m " + h)));
  await pg.addInitScript(() => {
    const inp = { id: "i", name: "Felucca", manufacturer: "", state: "connected", type: "input", onmidimessage: null, open: async () => {} };
    window.fwPush = (h) => { for (const f of h.match(/f0.*?f7/g) || []) inp.onmidimessage?.({ data: Uint8Array.from(f.match(/../g), (x) => parseInt(x, 16)) }); };
    const o = { id: "o", name: "Felucca", manufacturer: "", state: "connected", type: "output",
      send: (d) => window.fwSend([...d].map((x) => x.toString(16).padStart(2, "0")).join("")).then((h) => window.fwPush(h)) };
    window.midi = { inputs: new Map([["i", inp]]), outputs: new Map([["o", o]]), onstatechange: null };
    navigator.requestMIDIAccess = async () => window.midi;
  });
  const pass = async () => pg.evaluate((h) => window.fwPush(h), await say("p"));
  const till = async (f, what) => { let v; for (let i = 0; i < 200; i++) { v = await f(); if (v === true) break; await new Promise((r) => setTimeout(r, 50)); } ok(v === true, what, v); };
  const cell = (n) => pg.locator("#grid button").nth(n - 1), lab = (n) => cell(n).getAttribute("aria-label");
  const get = async (t, i) => (await say(`g ${t} ${i}`)).split(" ").map(Number);
  const shot = async (n) => { if (SHOTS) await pg.screenshot({ path: join(SHOTS, n + ".png") }); };
  await pg.goto(`http://localhost:${srv.address().port}/`);
  await shot("start");
  await pg.tap("#connect");
  await till(async () => (await lab(16)) !== null && await pg.locator("#grid").isVisible(), "connects to the firmware");
  const names = await pg.locator("#tracks small").allTextContents();
  ok(names.join() === "DRUM,LADDER,P5,ANALOG", "the fork's engines are there: DRUM, LADDER, P5", names);
  ok(/DMX/.test(await pg.locator("#tname").textContent()), "and the DMX kit");
  await pg.waitForFunction(() => dev.tracks[0].steps.every(Boolean));
  await cell(1).tap(); await cell(5).tap(); await cell(9).tap();
  await till(async () => (await get(0, 0))[4] === 1 && (await get(0, 4))[4] === 1 && (await get(0, 8))[4] === 1, "taps put kicks into the firmware's steps");
  await cell(5).tap();
  await till(async () => (await get(0, 4))[2] === 2, "a second tap takes one out");
  for (let i = 0; i < 7; i++) await cell(3).tap();
  await till(async () => (await get(0, 2))[4] === 1 && /KICK/.test(await lab(3)), "seven quick taps end on");
  await say("n 0 0 3"); await pass();
  await pg.waitForTimeout(100);
  await pg.locator("#lanes button").nth(3).tap(); await cell(1).tap();
  await till(async () => { const g = await get(0, 0); return g[4] === 9 && g[8] === 3; }, "a hat beside the kick; the FM-1's nudge survives");
  await say("h 0 12 3"); await pass();
  await till(async () => /HATCL/.test(await lab(13)), "a step set on the FM-1 shows on the page");
  await cell(1).dispatchEvent("pointerdown", { button: 0 });
  await till(() => pg.locator("#sheet").isVisible(), "holding a step opens its settings");
  await pg.tap("#sacc"); await pg.locator("#srep button").nth(2).tap();
  await pg.locator("#schance").fill("50");
  await till(async () => { const g = await get(0, 0); return g[5] === 8 && g[7] === 3 && g[6] === 50; }, "accent on the hat only, three repeats, 50% chance");
  await shot("sheet"); await pg.tap("#sdone"); await shot("steps");
  await pg.locator("#tracks button").nth(1).tap(); await pg.waitForTimeout(200);
  await pg.waitForFunction(() => dev.tracks[1].steps.every(Boolean));
  await pg.locator("#keys button", { hasText: /^E4$/ }).tap(); await cell(2).tap();
  await till(async () => { const g = await get(1, 1); return g[0] === 1 && g[1] === 64 && g[2] === 0; }, "a note on the LADDER track");
  await shot("notes");
  await pg.selectOption("select", "32");
  await till(async () => /32 steps/.test(await pg.locator("#tinfo").textContent()), "the pattern length");
  await say("s 2"); await pass();
  await till(async () => (await pg.locator("#tracks button").nth(2).getAttribute("aria-pressed")) === "true", "another track picked on the FM-1: the page follows");
  await pg.locator("#nav button").nth(1).tap();
  await pg.locator("#mix input").nth(1).fill("40"); await pg.locator("#mix button").nth(3).tap();
  await say("l 0 25"); await say("u 2 1"); await pass(); await pg.waitForTimeout(60); await pass();
  await till(async () => await pg.locator("#mix input").nth(0).inputValue() === "25" && await pg.locator("#mix button").nth(2).getAttribute("aria-pressed") === "true"
    && await pg.locator("#mix input").nth(1).inputValue() === "40", "mix: levels and mutes both ways");
  await shot("mix");
  await pg.setViewportSize({ width: 780, height: 360 }); await shot("mix-wide");
  await pg.locator("#nav button").nth(0).tap(); await say("s 0"); await pass(); await pg.waitForTimeout(300); await shot("steps-wide");
  const over = await pg.evaluate(() => [document.documentElement.scrollWidth - innerWidth, document.documentElement.scrollHeight - innerHeight,
    Math.min(...[...document.querySelectorAll("#grid button")].map((x) => Math.min(x.offsetWidth, x.offsetHeight)))]);
  ok(over[0] <= 0 && over[1] <= 0 && over[2] >= 44, "sideways: nothing cut off, steps at least 44 px", over);
  await pg.setViewportSize({ width: 384, height: 730 });
  /* sounds */
  const has = async (t) => (await say("P " + t)).split(" ").map(Number), before = (await get(0, 0)).join();
  await say("s 1"); await say("U 3"); await say("s 0"); await pass(); await pg.waitForTimeout(300);
  const kept = await has(1), step = (await get(1, 1)).join();
  await pg.tap("#sound");
  ok((await pg.locator("#engs button").allTextContents()).join() === "ANALOG,FM6,PHASE,LOFI,SAMPLE,VOICE,TRIO,WHEEL,GRAIN,PHYS,NOISE,SLICE,DRUM,LADDER,P5,My sounds", "every engine is offered");
  await pg.waitForTimeout(200); await shot("sounds");
  await pg.locator("#list button", { hasText: "70 KIT" }).tap();
  await till(async () => { const p = await has(0); return p[0] === 10 && p[1] === 4 && p[2] === 25 && (await get(0, 0)).join() === before; }, "the 70 kit loads; the steps and the level stay");
  await pg.locator("#strk button").nth(1).tap();
  await pg.locator("#engs button", { hasText: "P5" }).tap(); await pg.locator("#list button", { hasText: "SYNC LEAD" }).tap();
  await pg.locator("#strk button").nth(3).tap();
  await pg.locator("#engs button", { hasText: "LADDER" }).tap(); await pg.locator("#list button", { hasText: "SQUELCH" }).tap();
  await till(async () => (await has(1)).slice(0, 2).join() === "16,1" && (await has(3)).slice(0, 2).join() === "15,4" && (await has(0)).slice(0, 2).join() === "10,4"
    && (await get(1, 1)).join() === step, "sounds go to the track they were picked for");
  await pg.locator("#strk button").nth(1).tap(); await pg.locator("#engs button", { hasText: "My sounds" }).tap();
  await pg.locator("#list button", { hasText: "MY BASS" }).tap();
  await till(async () => (await has(1)).join() === kept.join(), "a saved sound comes back as it was");
  await pass(); await pg.waitForTimeout(300);
  ok(/MY BASS/.test(await pg.locator("#tname").textContent()), "and shows its name");
  await say("e 1 16 0"); await pass(); await pg.waitForTimeout(300);
  ok(/BRASS/.test(await pg.locator("#tname").textContent()), "a sound picked on the FM-1 shows on the page");
  await pg.setViewportSize({ width: 780, height: 360 }); await pg.locator("#engs button", { hasText: "P5" }).tap(); await shot("sounds-wide"); await pg.setViewportSize({ width: 384, height: 730 });
  await pg.tap("#sndone"); await shot("steps2");
  dead = true;
  await till(() => pg.locator("#start").isVisible(), "a dead cable ends the session");
  dead = false;
  await pg.tap("#demo");
  await till(() => pg.locator("#grid").isVisible(), "the demo opens without an FM-1");
  await pg.waitForTimeout(500); await shot("demo");
  ok(!errs.length, "no script errors", errs);
  await b.close(); srv.close(); fw.kill();
}
console.log(failed ? `${failed} FAILED` : "touch page: all passed");
process.exit(failed ? 1 : 0);
