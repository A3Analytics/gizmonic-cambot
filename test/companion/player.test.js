// Playing a recorded range: the Timeline's panel with the player, on a small
// fake page with its own clock. Run by test_static_js.py with node.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const STATIC = path.join(__dirname, "../../companion/src/cambot/static");

class El {
  constructor() {
    this.hidden = false; this.textContent = ""; this.className = ""; this.style = {}; this.handlers = {};
    this.disabled = false; this._src = null; this.attrs = {};
  }
  addEventListener(type, fn) { this.handlers[type] = fn; }
  fire(type, event = {}) { return this.handlers[type]({ preventDefault() {}, button: 0, pointerId: 1, ...event }); }
  removeAttribute(name) { if (name === "src") this._src = null; }
  setAttribute(k, v) { this.attrs[k] = v; }
  set src(url) { this._src = url; }
  get src() { return this._src; }
  append() {} replaceChildren() {} scrollIntoView() {} setPointerCapture() {} remove() {} click() {}
  getBoundingClientRect() { return { left: 0, top: 0, right: 1000, bottom: 300, width: 1000, height: 300 }; }
}

// Picture n of a piece: start marker, n, end marker.
const jpeg = (n) => [0xff, 0xd8, n, 0xff, 0, 7, 0xff, 0xd9];
const settle = async () => { for (let i = 0; i < 12; i++) await new Promise((done) => setImmediate(done)); };

// The Timeline with one minute chosen and Play pressed. Pieces are answered
// by hand; run(s) lets the page's clock go on.
function page({ mask = false } = {}) {
  const els = {};
  const $ = (id) => (els[id] ||= new El());
  const pieces = [];
  const timers = new Map();
  const waits = [];
  const shown = [];
  const revoked = [];
  const saved = [];
  let ids = 0;
  let now = 1000;
  const context = {
    $, console, Uint8Array, Blob: class { constructor(parts) { this.n = parts[0][2]; this.parts = parts; } }, AbortController,
    Intl, HEADERS: {}, PRIVACY: {}, clearTimeout() {},
    setTimeout: (fn, ms) => { if (ms === 1000) waits.push(fn); return 0; },
    setInterval: (fn) => { timers.set(++ids, fn); return ids; },
    clearInterval: (id) => timers.delete(id),
    performance: { now: () => now },
    Image: class { set src(url) { setImmediate(() => (url.endsWith(":99") ? this.onerror() : this.onload())); } },
    URL: { createObjectURL: (b) => { if (b.parts[0].parts) { saved.push({ ns: b.parts.map((x) => x.n) }); return "blob:file"; } shown.push(b.n); return `blob:${shown.length}:${b.n}`; }, revokeObjectURL: (u) => revoked.push(u) },
    document: { createElement: () => { const el = new El(); el.click = () => { saved.at(-1).name = el.download; saved.at(-1).href = el.href; }; return el; }, documentElement: {}, body: new El() },
    window: { addEventListener() {}, devicePixelRatio: 1 },
    getComputedStyle: () => ({ getPropertyValue: () => "" }),
    api: async () => ({ minutes: [], records: [], history: { minutes: 1, records: 0, last: null },
      sync: { face_mask: mask, caught_up: true } }),
    fetch: (url, options = {}) => new Promise((resolve, reject) => {
      if (url.includes("/frame?")) return;
      const q = new URLSearchParams(url.split("?")[1]);
      const from = Number(q.get("from"));
      const chunks = [];
      let wake = null;
      const push = (c) => { chunks.push(c); if (wake) { wake(); wake = null; } };
      const read = async () => {
        while (!chunks.length) await new Promise((r) => { wake = r; });
        const c = chunks.shift();
        if (c === "broken") throw new TypeError("network error");
        return c === "end" ? { done: true } : { done: false, value: Uint8Array.from(c) };
      };
      pieces.push({
        from, to: Number(q.get("to")), signal: options.signal,
        start: (expected) => resolve({ ok: true, status: 200, headers: { get: () => String(expected) }, body: { getReader: () => ({ read }) } }),
        send: (...ns) => push(ns.flatMap(jpeg)),
        raw: (bytes) => push(bytes),
        end: () => push("end"),
        breakOff: () => push("broken"),
        fail: (status, error, code) => resolve({ ok: false, status, json: async () => ({ error, code }) }),
        drop: () => reject(new TypeError("Failed to fetch")),
      });
    }),
  };
  vm.createContext(context);
  const code = ["picture.js", "player.js", "timeline.js"].map((f) => fs.readFileSync(path.join(STATIC, f), "utf8")).join("\n");
  vm.runInContext(`${code}\nthis.Timeline = Timeline;`, context);
  $("tl-frame").hidden = true;
  $("tl-progress").hidden = $("tl-stamp").hidden = $("save-card").hidden = true;
  context.Timeline.init();
  context.Timeline.show({ id: "cam-a", name: "A" });
  const p = {
    $, pieces, shown, revoked, saved, waits, Timeline: context.Timeline,
    async start(button = "tl-play") {
      await settle();
      const e = { clientX: 0, clientY: 10 };
      $("tl-day").fire("pointerdown", e); $("tl-day").fire("pointerup", e);
      $(button).fire("click");
      await settle();
    },
    async run(seconds) {
      for (let i = 0; i < seconds * 20; i++) {
        now += 50;
        for (const fn of [...timers.values()]) fn();
        await settle();
      }
    },
    async answer(i, ns) { pieces[i].start(ns.length); pieces[i].send(...ns); pieces[i].end(); await settle(); },
    play: () => $("tl-play").textContent,
    card: () => ($("save-card").hidden ? "" : $("save-text").textContent),
    state: () => ($("tl-frame-state").hidden ? "" : $("tl-frame-text").textContent),
    loaded: () => parseFloat($("tl-loaded").style.width),
    played: () => parseFloat($("tl-played").style.width),
    running: () => timers.size > 0,
  };
  return p;
}

const tens = (base) => Array.from({ length: 10 }, (_, i) => base + i);

const tests = {
  async "loads 20 seconds at a time and plays the first while the next loads"() {
    const p = page();
    await p.start();
    assert.equal(p.pieces.length, 1);
    assert.equal(p.pieces[0].to - p.pieces[0].from, 20);
    assert.equal(p.state(), "Loading the video…");
    assert.equal(p.play(), "Pause");
    await p.run(3);
    assert.equal(p.played(), 0, "the position waits for the first piece");
    await p.answer(0, tens(0));
    assert.equal(p.pieces.length, 2);
    assert.equal(p.pieces[1].from, p.pieces[0].to);
    assert.equal(p.loaded(), 33.3);
    await p.run(10.5);
    assert.equal(p.state(), "");
    assert.equal(p.$("tl-frame").hidden, false);
    assert.ok(Math.abs(p.played() - 17.5) < 0.5, `${p.played()}`);
    assert.match(p.$("tl-stamp").textContent, /^\d\d:\d\d:10$/);
    assert.match(p.$("tl-at").textContent, /:10$/, "the Timeline's time moves along");
    assert.deepEqual(p.shown, [0, 1, 2, 3, 4, 5]);
    assert.equal(p.revoked.length, p.shown.length - 1, "pictures no longer shown are let go");
  },

  async "the loaded bar grows within a piece"() {
    const p = page();
    await p.start();
    p.pieces[0].start(10);
    p.pieces[0].send(0, 1, 2, 3, 4, 5); // the end of the last one is not known yet
    await settle();
    assert.ok(Math.abs(p.loaded() - 100 / 6) < 0.5, `${p.loaded()}`);
    assert.equal(p.played(), 0);
  },

  async "starts within a piece when the rest will come in time, and not before"() {
    const p = page();
    await p.start();
    p.pieces[0].start(10);
    for (const n of [0, 1, 2]) { p.pieces[0].send(n); await p.run(1); }
    assert.equal(p.played(), 0, "4 s here, 8 s to wait for the rest");
    for (const n of [3, 4]) { p.pieces[0].send(n); await p.run(1); }
    assert.ok(p.played() > 0);
    assert.equal(p.state(), "");
    p.pieces[0].send(5, 6, 7, 8, 9, 10, 11); // two more than expected
    p.pieces[0].end();
    await p.run(18);
    assert.deepEqual(p.shown, Array.from({ length: 12 }, (_, i) => i));
    // a slow camera: nothing plays until nearly all of it is here
    const q = page();
    await q.start();
    q.pieces[0].start(10);
    for (let n = 0; n < 8; n++) { q.pieces[0].send(n); await q.run(8); }
    assert.equal(q.played(), 0);
    assert.equal(q.state(), "Loading the video…");
  },

  async "a piece that breaks off after its start played goes back to its beginning"() {
    const p = page();
    await p.start();
    p.pieces[0].start(10);
    p.pieces[0].send(0, 1, 2, 3, 4, 5, 6, 7);
    await p.run(3);
    assert.ok(p.played() > 0);
    p.pieces[0].breakOff();
    await p.run(0.1);
    assert.equal(p.state(), "The camera stopped sending the clip.");
    assert.equal(p.played(), 0);
    p.$("tl-play").fire("click");
    await settle();
    await p.answer(1, tens(0));
    await p.run(19);
    assert.deepEqual(p.shown.slice(-10), tens(0));
  },

  async "waits when loading falls behind, goes on, ends, and plays again from what it has"() {
    const p = page({ mask: true });
    await p.start();
    assert.match(p.state(), /^Loading the video… With face masking on, video loads slowly/);
    await p.answer(0, tens(0));
    await p.run(25);
    assert.match(p.state(), /^Loading more video…/);
    assert.equal(p.played(), 33.3);
    await p.answer(1, tens(10));
    await p.answer(2, tens(20));
    assert.equal(p.pieces.length, 3);
    await p.run(1);
    assert.equal(p.state(), "");
    await p.run(41);
    assert.equal(p.play(), "Play", "the end is noticed");
    assert.equal(p.running(), false);
    assert.equal(p.played(), 100);
    assert.equal(p.$("tl-frame").hidden, false, "the last picture stays");
    assert.deepEqual(p.shown, tens(0).concat(tens(10), tens(20)));
    p.$("tl-play").fire("click");
    await p.run(1);
    assert.equal(p.pieces.length, 3, "nothing is loaded twice");
    assert.equal(p.shown[30], 0);
  },

  async "pause keeps the place and goes on loading"() {
    const p = page();
    await p.start();
    await p.answer(0, tens(0));
    await p.run(4);
    p.$("tl-play").fire("click");
    assert.equal(p.play(), "Play");
    const at = p.played();
    await p.answer(1, tens(10));
    await p.run(5);
    assert.equal(p.played(), at);
    assert.equal(p.pieces.length, 3);
    p.$("tl-play").fire("click");
    await p.run(1);
    assert.ok(p.played() > at && p.played() < at + 3);
  },

  async "choosing another time stops loading"() {
    const p = page();
    await p.start();
    await p.answer(0, tens(0));
    await p.run(1);
    const e = { clientX: 0, clientY: 10 };
    p.$("tl-day").fire("pointerdown", e); p.$("tl-day").fire("pointerup", e);
    assert.ok(p.pieces[1].signal.aborted);
    assert.equal(p.running(), false);
    assert.ok(p.$("tl-progress").hidden && p.$("tl-stamp").hidden && p.$("tl-frame").hidden);
    assert.equal(p.play(), "Play");
    p.pieces[1].drop();
    await settle();
    assert.match(p.state(), /^Loading the picture from/);
  },

  async "a clip that breaks off plays what came, says so, and can be taken up again"() {
    const p = page();
    await p.start();
    await p.answer(0, tens(0));
    p.pieces[1].start(10);
    p.pieces[1].send(10, 11);
    p.pieces[1].breakOff();
    await p.run(0.1);
    assert.equal(p.state(), "");
    assert.equal(p.loaded(), 33.3);
    await p.run(21);
    assert.equal(p.state(), "The camera stopped sending the clip.");
    assert.equal(p.play(), "Play");
    p.$("tl-play").fire("click");
    await settle();
    assert.equal(p.pieces[2].from, p.pieces[1].from);
    await p.answer(2, tens(10));
    await p.run(2);
    assert.equal(p.state(), "");
  },

  async "a busy camera is asked again; other failures show their message"() {
    const p = page();
    await p.start();
    p.pieces[0].fail(409, "busy", "busy");
    await settle();
    assert.equal(p.pieces.length, 1);
    p.waits.shift()();
    await settle();
    assert.equal(p.pieces.length, 2);
    p.pieces[1].fail(502, "The camera could not read its SD card.");
    await settle();
    await p.run(1);
    assert.equal(p.state(), "The camera could not read its SD card.");
    assert.equal(p.play(), "Play");
  },

  async "a gap in the recording is jumped over, and a range without pictures says so"() {
    const gone = [404, "The camera has no pictures in that range.", "no_frames"];
    const p = page();
    await p.start();
    await p.answer(0, tens(0));
    p.pieces[1].fail(...gone);
    await settle();
    await p.answer(2, tens(20));
    await p.run(23);
    assert.ok(p.shown.includes(20), "the pictures after the gap show");
    const q = page();
    await q.start();
    for (let i = 0; i < 3; i++) { q.pieces[i].fail(...gone); await settle(); }
    await q.run(1);
    assert.equal(q.state(), gone[1]);
    assert.equal(q.play(), "Play");
  },

  async "pictures cut anywhere between chunks come out whole"() {
    const p = page();
    await p.start();
    const bytes = tens(0).flatMap(jpeg);
    p.pieces[0].start(10);
    for (let i = 0; i < bytes.length; i += 3) p.pieces[0].raw(bytes.slice(i, i + 3));
    p.pieces[0].end();
    await settle(); await settle(); await settle(); await settle();
    await p.run(19);
    assert.deepEqual(p.shown, tens(0));
  },

  async "a download while the player loads waits for it and asks the camera nothing again"() {
    const p = page();
    await p.start();
    await p.answer(0, tens(0));
    await p.run(2);
    p.$("tl-play").fire("click"); // paused, and loading goes on
    p.$("tl-download").fire("click");
    assert.match(p.card(), /^Preparing download: A, .*\(33%\)$/);
    assert.equal(p.$("tl-download").disabled, true);
    assert.equal(p.pieces.length, 2);
    await p.answer(1, tens(10));
    assert.match(p.card(), /\(66%\)$/);
    assert.equal(p.saved.length, 0);
    await p.answer(2, tens(20));
    assert.equal(p.pieces.length, 3);
    assert.deepEqual(p.saved[0].ns, [...tens(0), ...tens(10), ...tens(20)]);
    assert.match(p.saved[0].name, /^cam-a-\d{8}-\d{6}\.mjpg$/);
    assert.equal(p.saved[0].href, "blob:file");
    assert.equal(p.card(), "");
    assert.equal(p.$("tl-download").disabled, false);
    p.$("tl-download").fire("click"); // all here: saved at once
    assert.equal(p.saved.length, 2);
    assert.equal(p.pieces.length, 3);
    p.$("tl-play").fire("click"); // the clip on show still plays
    await p.run(1);
    assert.equal(p.play(), "Pause");
  },

  async "a download without playing loads the range, keeps the chosen time, and can be played"() {
    const p = page();
    await p.start("tl-download");
    const at = p.$("tl-at").textContent;
    await p.answer(0, tens(0));
    await p.run(3);
    assert.deepEqual([p.play(), p.shown, p.$("tl-at").textContent], ["Play", [], at]);
    assert.equal(p.loaded(), 33.3);
    p.$("tl-play").fire("click");
    await p.run(3);
    assert.ok(p.shown.length);
    await p.answer(1, tens(10));
    await p.answer(2, tens(20));
    assert.equal(p.saved.length, 1);
  },

  async "a download goes on when the Timeline is left or another time or camera is chosen"() {
    const leave = {
      page: (p) => p.Timeline.stop(),
      time: (p) => p.$("tl-clear").fire("click"),
      camera: (p) => p.Timeline.show({ id: "cam-b", name: "B" }),
    };
    for (const [what, go] of Object.entries(leave)) {
      const p = page();
      await p.start();
      p.$("tl-download").fire("click");
      go(p);
      await p.answer(0, tens(0));
      assert.match(p.card(), /^Preparing download: A, .*\(33%\)$/, what);
      assert.deepEqual([p.play(), p.$("tl-progress").hidden, p.running()], ["Play", true, false], what);
      await p.answer(1, tens(10));
      await p.answer(2, tens(20));
      assert.equal(p.saved[0].ns.length, 30, what);
      assert.match(p.saved[0].name, /^cam-a-/, what);
      assert.equal(p.card(), "", what);
      assert.deepEqual(p.shown, [], what);
    }
  },

  async "a download can be cancelled, on show or not"() {
    for (const away of [false, true]) {
      const p = page();
      await p.start("tl-download");
      if (away) p.Timeline.stop();
      p.$("save-cancel").fire("click");
      assert.equal(p.card(), "");
      if (away) assert.equal(p.pieces[0].signal.aborted, true);
      for (const i of [0, 1, 2]) if (p.pieces[i]) await p.answer(i, tens(i * 10));
      assert.equal(p.saved.length, 0);
    }
  },

  async "a download that fails says so, keeps what it has, and can be tried again from any page"() {
    const p = page();
    await p.start("tl-download");
    p.Timeline.stop();
    await p.answer(0, tens(0));
    p.pieces[1].start(10);
    p.pieces[1].send(10);
    p.pieces[1].breakOff();
    await settle();
    assert.match(p.card(), /^Could not download A, .*: The camera stopped sending the clip\.$/);
    assert.equal(p.$("save-retry").hidden, false);
    p.$("save-retry").fire("click");
    await settle();
    assert.match(p.card(), /^Preparing/);
    assert.equal(p.pieces[2].from, p.pieces[1].from);
    await p.answer(2, tens(10));
    await p.answer(3, tens(20));
    assert.equal(p.saved[0].ns.length, 30);
  },

  async "a range without pictures fails to download each time"() {
    const p = page();
    await p.start("tl-download");
    for (const i of [0, 1, 2]) { p.pieces[i].fail(404, "none", "no_frames"); await settle(); }
    assert.match(p.card(), /no pictures in that range/);
    p.$("save-retry").fire("click");
    await settle();
    assert.match(p.card(), /no pictures in that range/);
    p.$("save-cancel").fire("click");
    assert.equal(p.card(), "");
  },

  async "a picture that cannot be read is passed over"() {
    const p = page();
    await p.start();
    await p.answer(0, [0, 99, 2]);
    await p.run(16);
    assert.deepEqual(p.shown, [0, 99, 2]);
    assert.equal(p.$("tl-frame").src, "blob:3:2");
  },
};

(async () => {
  let failed = 0;
  for (const [name, run] of Object.entries(tests)) {
    try { await run(); console.log(`ok   ${name}`); } catch (err) { failed++; console.log(`FAIL ${name}\n${err.stack}`); }
  }
  process.exit(failed ? 1 : 0);
})();
