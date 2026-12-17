// What the Timeline says and draws about motion: levels without keyframes, and
// minutes whose motion is not known. Run by test_static_js.py with node.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const STATIC = path.join(__dirname, "../../companion/src/cambot/static");
const W = 1440; // a pixel a minute over a whole day
const DAY = Math.floor(new Date(2026, 11, 14).getTime() / 1000); // a fixed day
const at = (minute) => DAY + minute * 60;

class El {
  constructor() { this.style = {}; this.handlers = {}; this.children = []; this.hidden = false; this.textContent = ""; this.value = ""; }
  addEventListener(type, fn) { this.handlers[type] = fn; }
  append(...els) { this.children.push(...els); }
  replaceChildren(...els) { this.children = els; }
  removeAttribute() {}
  getBoundingClientRect() { return { left: 0, top: 0, right: W, bottom: 120, width: W, height: 120 }; }
}

// The Timeline showing one day's data; bars and hatching are recorded.
async function page(minutes, { records = [], sync = {} } = {}) {
  const els = {};
  const $ = (id) => (els[id] ||= new El());
  const drawn = { bars: [], hatched: [] };
  const g = new Proxy({ measureText: () => ({ width: 10 }) }, {
    get: (o, k) => {
      if (k in o) return o[k];
      if (k === "fillRect") return (x, y, w, h) => { if (o.fillStyle === "accent" && o.globalAlpha !== 0.28) drawn.bars.push({ x, h }); };
      if (k === "rect") return (x, y, w) => { if (o.strokeStyle === "muted" && w < W) drawn.hatched.push([x, x + w]); };
      return () => {};
    },
    set: (o, k, v) => { o[k] = v; return true; },
  });
  const now = at(1440) * 1000 + 1000; // the day is over
  class Clock extends Date {
    constructor(...a) { super(...(a.length ? a : [now])); }
    static now() { return now; }
  }
  const data = {
    minutes, records, thinned: false, history: { minutes: minutes.length, records: records.length, last: null },
    sync: { indexing: false, watch: false, caught_up: true, online: true, time_synced: true, error: "", motion_api: true, face_mask: true, ...sync },
  };
  const context = {
    $, console, setTimeout: () => 0, clearTimeout() {}, Intl, Date: Clock, HEADERS: {}, PRIVACY: {}, URL: {}, Image: El,
    document: {
      documentElement: {}, body: new El(),
      createElement: (tag) => Object.assign(new El(), tag === "canvas" ? { clientWidth: W, clientHeight: 120, getContext: () => g } : {}),
    },
    window: { addEventListener() {}, devicePixelRatio: 1 },
    getComputedStyle: () => ({ getPropertyValue: (n) => n.slice(2) }),
    api: async () => data,
  };
  vm.createContext(context);
  const code = ["picture.js", "player.js", "timeline.js"].map((f) => fs.readFileSync(path.join(STATIC, f), "utf8")).join("\n");
  vm.runInContext(`${code}\nthis.Timeline = Timeline;`, context);
  context.Timeline.init();
  context.Timeline.show({ id: "cam-a", name: "A" });
  $("tl-date").handlers.change({ target: { value: "2026-12-14" } });
  drawn.bars.length = 0;
  await new Promise((done) => setTimeout(done, 20));
  return {
    $, drawn,
    notices: () => $("tl-notices").children.map((c) => c.textContent).join("\n"),
    tip: (minute) => { $("tl-day").handlers.pointermove({ clientX: minute + 0.5, clientY: 10 }); return $("tl-tip").textContent; },
    bar: (minute) => Math.max(0, ...drawn.bars.filter((b) => Math.abs(b.x - minute) < 1).map((b) => b.h)),
  };
}

const min = (m, motion, checked = false) => ({ t: at(m), frames: 200, motion, motion_checked: checked });

const tests = {
  async "motion is drawn and named with indexing off"() {
    const p = await page([min(60, 0.001), min(61, 0.004), min(62, 0.25)]);
    assert.ok(p.bar(62) > p.bar(61) && p.bar(61) > 2 * p.bar(60), JSON.stringify(p.drawn.bars));
    assert.ok(p.bar(60) > 0, "no movement is a line, not a gap");
    assert.match(p.tip(61), /peak motion this minute 0\.4%/);
    assert.match(p.tip(62), /25%/);
    assert.match(p.tip(90), /nothing recorded/);
    assert.equal(p.drawn.hatched.length, 0);
    assert.ok(p.$("tl-unknown").hidden);
    assert.match(p.notices(), /Indexing is off/);
    assert.doesNotMatch(p.notices(), /no motion level/);
  },

  async "unknown motion is hatched and explained, not empty"() {
    const p = await page([min(60, null), min(61, null), min(62, 0)], { sync: { motion_api: false } });
    assert.deepEqual(p.drawn.hatched[0].map(Math.round), [60, 62]);
    assert.equal(p.bar(60), 0);
    assert.match(p.tip(60), /motion not known/);
    assert.match(p.tip(62), /0\.0%/);
    assert.equal(p.$("tl-unknown").hidden, false);
    assert.match(p.notices(), /2 recorded minutes have no motion level.*does not mean nothing moved.*firmware/);
  },

  async "waiting and gone are told apart"() {
    const p = await page([min(60, null), min(70, null, true)]);
    assert.match(p.notices(), /1 recorded minute has no motion level yet.*read from the camera/);
    assert.match(p.notices(), /1 recorded minute has no motion level \(hatched\) and .* no longer has the video/);
  },

  async "a keyframe's motion counts as known, as on older firmware"() {
    const p = await page([min(60, null)], { records: [{ t: at(60) + 20, motion: 0.02, caption: "", nouls: {} }], sync: { motion_api: false, indexing: true } });
    assert.equal(p.drawn.hatched.length, 0);
    assert.match(p.tip(60), /motion 2\.0%/);
    assert.equal(p.notices(), "");
  },

  async "the masking note follows the camera's setting"() {
    const note = async (face_mask) => (await page([], { sync: { face_mask } })).$("tl-mask").textContent;
    assert.match(await note(true), /masks faces/);
    assert.match(await note(false), /masking is off/);
    assert.match(await note(null), /not known/);
  },
};

(async () => {
  let failed = 0;
  for (const [name, run] of Object.entries(tests)) {
    try { await run(); console.log(`ok   ${name}`); } catch (err) { failed++; console.log(`FAIL ${name}\n${err.stack}`); }
  }
  process.exit(failed ? 1 : 0);
})();
