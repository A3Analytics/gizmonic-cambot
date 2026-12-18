// The Scene page's logic (A-7, A-10): saving nouls with their alert web
// address, what failed tests say, and the alert status. Run by
// test_static_js.py with node.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const file = path.join(__dirname, "../../companion/src/cambot/static/scene.js");
const Scene = vm.runInNewContext(`${fs.readFileSync(file, "utf8")}\nScene`, {});
const HOOK = "https://hooks.slack.com/services/T000/B000/secretsecret";
const edits = (more = {}) => ({ label: "Is a hand in view?", instructions: "Any hand.", url: "", when: "yes",
  remove: false, ...more });

// A new noul gets a name from its question, examples, and the alert typed.
let made = Scene.build(null, edits({ url: HOOK, when: "no" }));
assert.equal(made.body.name, "is_a_hand_in_view");
assert.deepEqual(made.body.alert, { when: "no", url: HOOK });
assert.deepEqual(made.body.examples, []);
assert.equal(Scene.build(null, edits({ url: "" })).body.alert, undefined, "no address, no alert");
assert.equal(Scene.build(null, edits({ label: "Test" })).body.name, "noul", "\"test\" is not a valid name");

// Saving an edited noul keeps its saved address unless it is replaced or removed,
// and keeps the examples and box the page does not edit.
const saved = { name: "hand", label: "Old", instructions: "Old.", examples: [{ id: "a", polarity: "yes" }],
  box: { enabled: false }, alert: { when: "yes", url: HOOK } };
made = Scene.build(saved, edits({ when: "no" }));
assert.deepEqual(made.body.alert, { when: "no", url: HOOK });
assert.deepEqual(made.body.examples, saved.examples);
assert.deepEqual(made.body.box, saved.box);
assert.equal(made.body.name, "hand");
assert.equal(Scene.build(saved, edits({ remove: true })).body.alert, undefined);
assert.equal(Scene.build(saved, edits({ url: "https://example.com/new" })).body.alert.url, "https://example.com/new");
assert.equal(saved.alert.url, HOOK, "the saved noul is not changed");

// Problems are found before anything is sent.
assert.match(Scene.build(null, edits({ label: "" })).problem, /question/);
assert.match(Scene.build(null, edits({ instructions: "" })).problem, /yes/);
assert.match(Scene.build(null, edits({ url: "http://hooks.slack.com/x" })).problem, /https/);
assert.match(Scene.build(null, edits({ url: "https://a b" })).problem, /https/);

// A failed test says what to do, and which problem it was.
const said = (status, data) => Scene.testProblem({ status, data });
assert.match(said(409, { error: "no_key", key: "jev" }), /no JEV key/);
assert.match(said(502, { error: "model", reason: "key", status: 401 }), /refused the key \(HTTP 401\)/);
assert.match(said(502, { error: "model", reason: "credit", status: 402 }), /out of credit/);
assert.match(said(502, { error: "model", reason: "limit", status: 429 }), /too many requests/);
assert.match(said(502, { error: "model", reason: "network", status: 0 }), /could not reach JEV/);
assert.match(said(502, { error: "model" }), /did not give a score/, "older firmware gives no reason");
assert.match(said(504, { error: "timeout" }), /45 s/);
assert.match(said(503, { error: "busy" }), /another noul/);
assert.match(said(0, null), /did not answer/);

// The alert status names the time, noul, side and reply, never an address.
const sent = Scene.describe({ at: 1797273005, noul: "hand", when: "yes", status: 200, latency_ms: 3250, error: null }, false);
assert.match(sent, /hand \(yes\)/);
assert.match(sent, /HTTP 200/);
assert.match(sent, /3\.3 s after the picture/);
const failed = Scene.describe({ at: 1797273005, noul: "hand", when: "yes", status: null, latency_ms: null,
  error: "network" }, true);
assert.match(failed, /no reply/);
assert.ok(!/after the picture/.test(failed));
assert.equal(Scene.describe(null, true), "None since the camera started.");
assert.ok(!/https?:/.test(sent + failed));

// The page never writes a key or address into the page's HTML.
const source = fs.readFileSync(file, "utf8");
assert.ok(!/innerHTML\s*=\s*[^\s'"]/.test(source), "innerHTML only with fixed text");
console.log("scene: ok");
