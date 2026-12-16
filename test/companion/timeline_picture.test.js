// The Timeline's picture panel and the shared Picture helper, on a small fake
// page. Run by test_static_js.py with node; no packages needed.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const STATIC = path.join(__dirname, "../../companion/src/cambot/static");

class El {
  constructor() {
    this.hidden = false; this.textContent = ""; this.className = ""; this.style = {}; this.handlers = {};
    this.disabled = false; this._src = null; this.sources = [];
  }
  addEventListener(type, fn) { this.handlers[type] = fn; }
  fire(type, event = {}) { return this.handlers[type]({ preventDefault() {}, button: 0, pointerId: 1, ...event }); }
  removeAttribute(name) { if (name === "src") this._src = null; }
  setAttribute() {}
  set src(url) { this._src = url; this.sources.push(url); }
  get src() { return this._src; }
  append() {} replaceChildren() {} scrollIntoView() {} setPointerCapture() {} remove() {} click() {}
  getBoundingClientRect() { return { left: 0, top: 0, right: 1000, bottom: 300, width: 1000, height: 300 }; }
}

// A page with the Timeline open on camera cam-a, and a list of requests for
// pictures that the test answers by hand.
function page() {
  const els = {};
  const $ = (id) => (els[id] ||= new El());
  const frames = [];
  const revoked = [];
  const probes = [];
  let blobs = 0;
  let clipAnswer = null;
  const context = {
    $, console, setTimeout: (fn, ms) => (ms > 1000 ? 0 : setTimeout(fn, 1)), clearTimeout, Intl, HEADERS: {}, PRIVACY: { clear: ["No faces found", "ok"] },
    Image: class extends El { constructor() { super(); probes.push(this); } },
    URL: { createObjectURL: () => `blob:${++blobs}`, revokeObjectURL: (u) => revoked.push(u) },
    document: { createElement: () => new El(), createTextNode: () => new El(), documentElement: {}, body: new El(), visibilityState: "visible" },
    window: { addEventListener() {}, devicePixelRatio: 1 },
    getComputedStyle: () => ({ getPropertyValue: () => "" }),
    api: async (url) => {
      if (url.endsWith("/clip")) return clipAnswer ? clipAnswer() : { url: "/clip/x" };
      return new Promise(() => {}); // the day's data never arrives; not under test
    },
    fetch: (url) => new Promise((resolve, reject) => frames.push({
      url,
      ok: (taken = "") => resolve({ ok: true, status: 200, blob: async () => ({}), headers: { get: (h) => (h === "X-Cambot-Time" ? taken : "clear") } }),
      fail: (status, error) => resolve({ ok: false, status, json: async () => ({ error }), headers: { get: () => null } }),
      drop: () => reject(new TypeError("Failed to fetch")),
    })),
  };
  vm.createContext(context);
  const code = ["picture.js", "timeline.js"].map((f) => fs.readFileSync(path.join(STATIC, f), "utf8")).join("\n");
  vm.runInContext(`${code}\nthis.Timeline = Timeline; this.Picture = Picture;`, context);
  const img = $("tl-frame");
  img.hidden = true; // as in index.html
  context.Timeline.init();
  context.Timeline.show({ id: "cam-a", name: "A" });
  context.Timeline.init = null;
  return {
    $, img, frames, revoked, probes, Picture: context.Picture, Timeline: context.Timeline,
    onClip: (fn) => { clipAnswer = fn; },
    clickAt: (x) => { const e = { clientX: x, clientY: 10 }; $("tl-day").fire("pointerdown", e); $("tl-day").fire("pointerup", e); },
    state: () => ($("tl-frame-state").hidden ? "" : $("tl-frame-text").textContent),
    loading: () => !$("tl-frame-state").hidden && !$("tl-frame-spinner").hidden,
  };
}

const settle = () => new Promise((done) => setTimeout(done, 20));
// What the user must never see: the <img> on the page without a loaded picture.
const gone = (p) => assert.ok(p.img.hidden, "the <img> must be hidden without a picture");

const tests = {
  async "hidden while loading, shown once loaded"() {
    const p = page();
    gone(p);
    p.clickAt(0);
    gone(p);
    assert.ok(p.loading());
    assert.match(p.state(), /^Loading the picture from \d\d:\d\d:\d\d/);
    assert.equal(p.frames.length, 1);
    p.frames[0].ok();
    await settle();
    gone(p); // the bytes are here, the picture is not decoded yet
    assert.ok(p.loading());
    p.img.onload();
    await settle();
    assert.equal(p.img.hidden, false);
    assert.equal(p.state(), "");
  },

  async "a failure shows only the message"() {
    const p = page();
    p.clickAt(0);
    p.frames[0].fail(404, "The camera has no picture near that time.");
    await settle();
    gone(p);
    assert.equal(p.state(), "The camera has no picture near that time.");
    assert.equal(p.loading(), false);
    // also when the companion is gone, and when the bytes are no picture
    p.$("tl-fwd").fire("click");
    p.frames[1].drop();
    await settle();
    gone(p);
    assert.equal(p.state(), "Could not reach the companion.");
    p.$("tl-fwd").fire("click");
    p.frames[2].ok();
    await settle();
    p.img.onerror();
    await settle();
    gone(p);
    assert.equal(p.img.src, null);
    assert.equal(p.state(), "The picture could not be shown.");
  },

  async "stepping drops the late answer and asks only for the last time"() {
    const p = page();
    p.clickAt(0);
    p.$("tl-fwd").fire("click");
    p.$("tl-fwd").fire("click");
    assert.equal(p.frames.length, 1, "one request at a time");
    p.frames[0].ok();
    await settle();
    assert.deepEqual(p.img.sources, [], "the older picture is never put on the page");
    gone(p);
    assert.ok(p.loading());
    assert.equal(p.frames.length, 2);
    const t = (i) => Number(p.frames[i].url.split("t=")[1]);
    assert.equal(t(1) - t(0), 20);
    p.frames[1].ok();
    await settle();
    p.img.onload();
    await settle();
    assert.equal(p.img.hidden, false);
    // the next step hides the old picture again at once
    p.$("tl-back").fire("click");
    gone(p);
    assert.ok(p.loading());
    assert.deepEqual(p.revoked, ["blob:1"]);
  },

  async "a late failure does not replace a newer request's loading state"() {
    const p = page();
    p.clickAt(0);
    p.$("tl-fwd").fire("click");
    p.frames[0].fail(502, "old failure");
    await settle();
    assert.ok(p.loading());
    gone(p);
  },

  async "switching cameras empties the panel and does not wait for the old one"() {
    const p = page();
    p.clickAt(0);
    p.Timeline.stop();
    p.Timeline.show({ id: "cam-b", name: "B" });
    gone(p);
    assert.equal(p.state(), "");
    p.clickAt(0);
    assert.equal(p.frames.length, 2);
    assert.match(p.frames[1].url, /cam-b/);
    p.frames[0].ok(); // the old camera answers late
    await settle();
    assert.deepEqual(p.img.sources, []);
    assert.ok(p.loading());
    p.frames[1].ok();
    await settle();
    p.img.onload();
    await settle();
    assert.equal(p.img.hidden, false);
  },

  async "a clip: loading, playing, broken off, and stopped"() {
    const p = page();
    p.clickAt(0);
    p.frames[0].ok();
    await settle();
    p.img.onload();
    await settle();
    p.$("tl-play").fire("click");
    gone(p);
    assert.equal(p.state(), "Loading the clip…");
    await settle();
    assert.equal(p.img.src, "/clip/x");
    gone(p);
    p.img.onload();
    await settle();
    assert.equal(p.img.hidden, false);
    assert.equal(p.state(), "");
    p.img.onload(); // later frames of the stream change nothing
    p.img.onerror();
    await settle();
    gone(p);
    assert.match(p.state(), /^The clip stopped/);
    // one that never starts
    p.$("tl-play").fire("click");
    await settle();
    p.img.onerror();
    await settle();
    gone(p);
    assert.match(p.state(), /^The clip could not be played/);
    // Stop goes back to the picture at that time
    p.$("tl-play").fire("click");
    await settle();
    p.img.onload();
    await settle();
    p.$("tl-play").fire("click");
    gone(p);
    assert.ok(p.loading());
  },

  async "choosing a time while the clip link is on its way wins"() {
    const p = page();
    p.clickAt(0);
    p.frames[0].ok();
    await settle();
    let give;
    p.onClip(() => new Promise((r) => { give = r; }));
    p.$("tl-play").fire("click");
    p.$("tl-fwd").fire("click");
    give({ url: "/clip/late" });
    await settle();
    assert.ok(!p.img.sources.includes("/clip/late"));
    assert.ok(p.loading());
  },

  async "a busy camera is asked again"() {
    const p = page();
    p.clickAt(0);
    p.frames[0].fail(409, "busy");
    await settle();
    assert.equal(p.frames.length, 2);
    assert.ok(p.loading());
    gone(p);
  },

  async "the time of the picture is given when it is not the time chosen"() {
    const p = page();
    p.clickAt(0);
    const t = Number(p.frames[0].url.split("t=")[1]);
    p.frames[0].ok(new Date((t + 40) * 1000).toISOString());
    await settle();
    p.img.onload();
    await settle();
    assert.match(p.$("tl-taken").textContent, /^nearest picture: \d\d:\d\d:40$/);
  },

  async "the live view keeps its picture until the next one has loaded"() {
    const p = page();
    const live = new El();
    live.hidden = true;
    const first = p.Picture.swap(live, "blob:a");
    assert.ok(live.hidden);
    p.probes[0].onload();
    assert.equal(await first, true);
    assert.equal(live.hidden, false);
    const bad = p.Picture.swap(live, "blob:bad");
    p.probes[1].onerror();
    await assert.rejects(bad);
    assert.equal(live.src, "blob:a");
    const late = p.Picture.swap(live, "blob:late");
    p.Picture.clear(live); // another camera was chosen
    p.probes[2].onload();
    assert.equal(await late, false);
    assert.ok(live.hidden && live.src === null);
  },
};

(async () => {
  let failed = 0;
  for (const [name, run] of Object.entries(tests)) {
    try { await run(); console.log(`ok   ${name}`); } catch (err) { failed++; console.log(`FAIL ${name}\n${err.stack}`); }
  }
  process.exit(failed ? 1 : 0);
})();
