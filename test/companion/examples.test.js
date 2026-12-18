// Noul example pictures (A-10): picture sizes, new ids, and the noul as it is
// stored after adding, switching or removing an example. Run by
// test_static_js.py with node. The browser parts (canvas, fetch) are checked
// on a real camera.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const file = path.join(__dirname, "../../companion/src/cambot/static/examples.js");
const Examples = vm.runInNewContext(`${fs.readFileSync(file, "utf8")}\nExamples`, {});

// The camera's limits: four pictures a noul, each a JPEG under 80 KB.
assert.equal(Examples.MAX, 4);
assert.equal(Examples.LIMIT, 80 * 1024);

// Pictures are scaled to fit the camera's 640 x 480, never up.
assert.deepEqual(Examples.fit(4032, 3024), { w: 640, h: 480 });
assert.deepEqual(Examples.fit(3024, 4032), { w: 360, h: 480 }, "portrait keeps its shape");
assert.deepEqual(Examples.fit(2000, 500), { w: 640, h: 160 });
assert.deepEqual(Examples.fit(320, 240), { w: 320, h: 240 }, "a small picture stays its size");

// A new id says its side, uses only characters the camera takes, and is new.
const id = Examples.newId("yes", [], 1797273005000);
assert.match(id, /^yes-[0-9a-z]+$/);
assert.ok(id.length <= 31);
const taken = [{ id, polarity: "yes" }];
assert.notEqual(Examples.newId("yes", taken, 1797273005000), id);

// Adding lists the picture at the end; switching keeps its place; removing
// takes only that one. The noul given is never changed.
const noul = { name: "hand", label: "Hand?", instructions: "Any hand.", alert: { when: "yes", url: "https://x.test/h" },
  examples: [{ id: "a", polarity: "yes" }, { id: "b", polarity: "no" }] };
const before = JSON.stringify(noul);
let next = Examples.withExample(noul, "c", "no");
assert.deepEqual(next.examples.map((e) => e.id), ["a", "b", "c"]);
assert.equal(next.alert.url, noul.alert.url, "the rest of the noul is sent back as it was");
next = Examples.withExample(noul, "a", "no");
assert.deepEqual(next.examples, [{ id: "a", polarity: "no" }, { id: "b", polarity: "no" }]);
next = Examples.withExample(noul, "b", null);
assert.deepEqual(next.examples, [{ id: "a", polarity: "yes" }]);
assert.deepEqual(Examples.withExample({ name: "new" }, "a", "yes").examples, [{ id: "a", polarity: "yes" }]);
assert.equal(JSON.stringify(noul), before);

// The note under the buttons says what happens to faces, from the camera's setting.
assert.match(Examples.maskNote({ face_mask: "off" }), /off/);
assert.match(Examples.maskNote({ face_mask: "fast" }), /masks faces/);
assert.equal(Examples.maskNote(null), "", "unknown: say nothing rather than guess");

// Thumbnails go through Picture, like every camera picture on the page.
const source = fs.readFileSync(file, "utf8");
assert.ok(!/\.src\s*=/.test(source), "use Picture.show");
assert.ok(!/innerHTML\s*=\s*[^\s'"]/.test(source), "innerHTML only with fixed text");
console.log("examples: ok");
