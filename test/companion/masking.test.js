// The Face masking switch, on a fake page. Run by test_static_js.py with node.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const FILE = path.join(__dirname, "../../companion/src/cambot/static/masking.js");
const A = { id: "cam-a", name: "Bench" };
const B = { id: "cam-b", name: "Door" };
const settle = () => new Promise((done) => setTimeout(done, 5));

// The answers to the page's requests are given by hand, oldest first.
function page({ yes = true } = {}) {
  const els = {};
  const $ = (id) => (els[id] ||= { checked: false, disabled: true, hidden: true, textContent: "", addEventListener(t, fn) { this[t] = fn; } });
  const asked = [];
  const calls = [];
  const context = {
    $, cameraBase: (id) => `/cam/${id}`,
    confirm: (text) => { asked.push(text); return yes; },
    api: (url, options = {}) => new Promise((resolve, reject) => calls.push({
      url, method: options.method || "GET", body: options.body && JSON.parse(options.body),
      say: async (face_mask) => { resolve({ face_mask }); await settle(); },
      fail: async (message) => { reject(new Error(message)); await settle(); },
    })),
  };
  vm.createContext(context);
  vm.runInContext(`${fs.readFileSync(FILE, "utf8")}\nthis.Masking = Masking;`, context);
  context.Masking.init();
  const box = $("mask-toggle");
  return {
    box, asked, calls, show: context.Masking.show,
    flip: () => { box.checked = !box.checked; box.change(); },
    note: () => ($("mask-error").hidden ? "" : $("mask-error").textContent),
  };
}

async function shown(on, options) {
  const p = page(options);
  p.show(A);
  assert.ok(p.box.disabled, "off-limits until the camera has answered");
  await p.calls[0].say(on ? "on" : "off");
  assert.equal(p.box.checked, on);
  assert.equal(p.box.disabled, false);
  return p;
}

const tests = {
  async "turning it off asks first and then tells the camera"() {
    const p = await shown(true);
    p.flip();
    assert.match(p.asked[0], /^Turn off face masking on Bench\?[^]*AI model providers/);
    assert.equal(p.calls[1].url, "/cam/cam-a/api/v1/privacy");
    assert.deepEqual([p.calls[1].method, p.calls[1].body], ["POST", { face_mask: "off" }]);
    assert.ok(p.box.disabled);
    await p.calls[1].say("off");
    assert.equal(p.box.checked, false);
    assert.equal(p.box.disabled, false);
    assert.equal(p.note(), "");
  },

  async "answering no changes nothing"() {
    const p = await shown(true, { yes: false });
    p.flip();
    await settle();
    assert.equal(p.box.checked, true);
    assert.equal(p.calls.length, 1);
  },

  async "turning it on does not ask"() {
    const p = await shown(false);
    p.flip();
    assert.equal(p.asked.length, 0);
    assert.deepEqual(p.calls[1].body, { face_mask: "on" });
    await p.calls[1].say("on");
    assert.equal(p.box.checked, true);
  },

  async "after a failure it shows what the camera says"() {
    const p = await shown(true);
    p.flip();
    await p.calls[1].fail("no answer");
    await p.calls[2].say("on");
    assert.equal(p.box.checked, true);
    assert.equal(p.note(), "Face masking is still on: no answer");
    p.flip(); // the answer was lost, the change was made
    assert.equal(p.note(), "");
    await p.calls[3].fail("no answer");
    await p.calls[4].say("off");
    assert.equal(p.box.checked, false);
    assert.equal(p.note(), "");
  },

  async "when the camera is gone it does not claim either way"() {
    const p = await shown(true);
    p.flip();
    await p.calls[1].fail("no answer");
    await p.calls[2].fail("no answer");
    assert.ok(p.box.disabled);
    assert.match(p.note(), /^It is not known whether face masking is on/);
  },

  async "an offline camera, or one without the setting, leaves it off-limits"() {
    const p = page();
    p.show(A);
    await p.calls[0].fail("offline");
    assert.ok(p.box.disabled);
  },

  async "a late answer from another camera is dropped"() {
    const p = await shown(true);
    p.flip();
    p.show(B);
    await p.calls[2].say("on");
    await p.calls[1].say("off");
    assert.equal(p.box.checked, true);
    assert.equal(p.box.disabled, false);
  },
};

(async () => {
  let failed = 0;
  for (const [name, run] of Object.entries(tests)) {
    try { await run(); console.log(`ok   ${name}`); } catch (err) { failed++; console.log(`FAIL ${name}\n${err.stack}`); }
  }
  process.exit(failed ? 1 : 0);
})();
