// The setup page's logic against a pretend board: the real esptool-js and the
// real Improv client, no page. Run by test_setup_page.py with node.
import assert from "node:assert";
import { createHash } from "node:crypto";
import { test } from "node:test";
import { FakeBoard, FakeSerial, fakeImage } from "./fake_board.js";
import { Flow } from "../../companion/src/cambot/static/setup/flow.js";
import { Reader, packet, parseSetupLink, wifiPayload } from "../../companion/src/cambot/static/setup/improv.js";
import { md5 } from "../../companion/src/cambot/static/setup/md5.js";
import { agentPrompt, classify, problem } from "../../companion/src/cambot/static/setup/problems.js";
import { without } from "../../companion/src/cambot/static/setup/flash.js";
import { Link } from "../../companion/src/cambot/static/setup/serial.js";

const NEW = fakeImage("v9.9.9");
const OLD = fakeImage("v1.0.0");
const PASSWORD = "correct horse";
const NVS = [0x9000, 0x19000];

function host({ image = NEW, sum = true, manifest = true, split = false } = {}) {
  const files = { "SHA256SUMS": sum && `${createHash("sha256").update(sum === true ? image : "x").digest("hex")}  fw.bin\n`, "fw.bin": image };
  if (manifest) files["manifest.json"] = JSON.stringify({ version: "v9.9.9", builds: [{ chipFamily: "ESP32-S3", parts: [{ path: "fw.bin", offset: 0 }] }] });
  if (split) { // like package_release.py: separate images, none over the settings
    const parts = [[0, 0x1000], [0x8000, 0xc00], [0x19000, 0x2000], [0x20000, 40000]]
      .map(([offset, size]) => ({ path: `${offset}.bin`, offset, data: image.slice(offset, offset + size) }));
    files["manifest.json"] = JSON.stringify({ version: "v9.9.9", builds: [{ chipFamily: "ESP32-S3", parts: parts.map(({ path, offset }) => ({ path, offset })) }] });
    for (const { path, data } of parts) files[path] = data;
  }
  return async (url) => {
    const body = files[String(url).split("/firmware/")[1]];
    return body ? new Response(body) : new Response("<!DOCTYPE html>", { status: 404 });
  };
}

function setup(board, { get = host(), linux = false } = {}) {
  const serial = new FakeSerial(board);
  const screens = [];
  const flow = new Flow({
    serial, linux, get, manifestUrl: "https://example.test/setup/firmware/manifest.json",
    esptool: () => import("../../companion/src/cambot/static/setup/vendor/esptool-js-0.7.1.js"),
    times: { ask: 60, quiet: 250, boot: 1500, rejoin: 500, poll: 20 },
    onChange: (s) => { if (screens.at(-1) !== s.screen) screens.push(s.screen); },
  });
  return { flow, serial, screens };
}

const region = (board, [from, to]) => board.flash.slice(from, to);

test("md5 matches node's", () => {
  for (const n of [0, 1, 55, 56, 63, 64, 65, 5000]) {
    const data = Uint8Array.from({ length: n }, (_, i) => i * 31);
    assert.equal(md5(data), createHash("md5").update(data).digest("hex"));
  }
});

test("reader splits log lines from packets, across chunks and after damage", () => {
  const good = packet(1, [4]);
  const bad = packet(1, [4]); bad[9] ^= 1;
  const text = (s) => [...new TextEncoder().encode(s)];
  const all = [...text("wifi=ip\nIMP\n"), ...bad, ...text("\n"), ...good, ...text("\nend\n")];
  const reader = new Reader();
  const got = { packets: [], lines: [] };
  for (const b of all) { const r = reader.feed([b]); got.packets.push(...r.packets); got.lines.push(...r.lines); }
  assert.deepEqual(got.packets, [{ type: 1, data: Uint8Array.of(4) }]);
  assert.equal(got.lines[0], "wifi=ip");
  assert.equal(got.lines.at(-1), "end");
});

test("wifi names and passwords are counted in bytes", () => {
  assert.deepEqual(wifiPayload("é", "p"), [2, 0xc3, 0xa9, 1, 0x70]);
  assert.throws(() => wifiPayload("", "x"), RangeError);
  assert.throws(() => wifiPayload("é".repeat(17), "x"), RangeError);
});

test("setup links from the camera only", () => {
  assert.equal(parseSetupLink("http://10.0.0.7/setup#code=ABCDEFGHJK23").ip, "10.0.0.7");
  assert.equal(parseSetupLink("http://evil.example/setup#code=ABCDEFGHJK23"), null);
});

test("without() cuts one range out of the image", () => {
  const parts = without([{ address: 0, data: Uint8Array.from([0, 1, 2, 3, 4, 5]) }], { offset: 2, size: 2 });
  assert.deepEqual(parts.map((p) => [p.address, [...p.data]]), [[0, [0, 1]], [4, [4, 5]]]);
});

test("an empty board: install, join, finish", async () => {
  const board = new FakeBoard();
  const { flow, screens } = setup(board);
  await flow.connect();
  assert.equal(flow.state.screen, "empty");
  await flow.install(); // nothing to lose, so no question
  assert.equal(flow.state.screen, "wifi");
  assert.deepEqual(region(board, [0, NEW.length]), NEW);
  assert.deepEqual(flow.state.networks.map((n) => n.ssid), ["Lab"]);
  await flow.join("Lab", PASSWORD);
  assert.deepEqual(screens, ["checking", "empty", "preparing", "writing", "restarting", "wifi", "joining", "done"]);
  assert.deepEqual(flow.state.result, { link: "http://192.168.1.42/setup#code=ABCDEFGHJK23", ip: "192.168.1.42", code: "ABCDEFGHJK23", id: "cambot-ab12" });
  assert.equal(flow.state.mac, "02:00:56:78:ab:12");
  assert.equal(board.opened, false, "the port is free for other programs");
});

test("a camera that only needs Wi-Fi is not flashed", async () => {
  const board = new FakeBoard({ image: OLD });
  const { flow } = setup(board);
  await flow.connect();
  assert.deepEqual(flow.state.camera, { id: "cambot-ab12", version: "v1.0.0", onWifi: false });
  await flow.wifi();
  await flow.join("Lab", PASSWORD);
  assert.equal(flow.state.screen, "done");
  assert.equal(board.blocks, 0);
});

test("a set-up camera: nothing is written before the choice, and keeping keeps", async () => {
  const board = new FakeBoard({ image: OLD, settings: { ssid: "Lab" } });
  const before = region(board, NVS);
  const { flow } = setup(board);
  await flow.connect();
  assert.equal(flow.state.camera.onWifi, true);
  await flow.install();
  assert.equal(flow.state.screen, "confirm");
  assert.equal(flow.state.canKeep, true);
  assert.equal(board.blocks, 0);
  await flow.write(true);
  assert.equal(flow.state.screen, "done"); // it rejoined its network
  assert.equal(flow.state.camera.version, "v9.9.9");
  assert.deepEqual(region(board, NVS), before);
});

for (const split of [false, true]) {
  const form = split ? "separate images" : "one merged image";
  test(`${form}: keeping keeps and erasing erases`, async () => {
    for (const keep of [true, false]) {
      const board = new FakeBoard({ image: OLD, settings: { ssid: "Lab" } });
      const { flow } = setup(board, { get: host({ split }) });
      await flow.connect();
      await flow.install();
      assert.equal(flow.state.canKeep, true);
      await flow.write(keep);
      assert.equal(board.hasSettings, keep);
      assert.equal(flow.state.screen, keep ? "done" : "wifi");
      assert.equal(flow.state.camera.version, "v9.9.9");
    }
  });
}

test("a set-up camera: cancel leaves it as it was and running", async () => {
  const board = new FakeBoard({ image: OLD, settings: { ssid: "Lab" } });
  const { flow } = setup(board);
  await flow.connect();
  await flow.install();
  await flow.cancelInstall();
  assert.equal(flow.state.screen, "found");
  assert.equal(flow.state.camera.version, "v1.0.0");
  assert.equal(board.blocks, 0);
});

test("another partition layout: settings cannot be kept, and the page says so", async () => {
  const board = new FakeBoard({ image: fakeImage("v0.1.0", 0x6000), settings: { ssid: "Lab" } });
  const { flow } = setup(board);
  await flow.connect();
  await flow.install();
  assert.equal(flow.state.screen, "confirm");
  assert.equal(flow.state.canKeep, false);
});

test("wrong password, unknown network, then the right one", async () => {
  const { flow } = setup(new FakeBoard({ image: NEW }));
  await flow.connect();
  await flow.wifi();
  await flow.join("Lab", "wrong password");
  assert.equal(flow.state.screen, "wifi");
  assert.match(flow.state.joinError, /did not accept that password/);
  await flow.join("Lab-5G", PASSWORD);
  assert.match(flow.state.joinError, /2\.4 GHz/);
  await flow.join("Lab", PASSWORD);
  assert.equal(flow.state.screen, "done");
});

test("an empty scan still lets a typed name join", async () => {
  const { flow } = setup(new FakeBoard({ image: NEW, emptyScan: true }));
  await flow.connect();
  await flow.wifi();
  assert.deepEqual(flow.state.networks, []);
  await flow.join("Lab", PASSWORD);
  assert.equal(flow.state.screen, "done");
});

test("reading the MAC address restarts the camera and returns to it", async () => {
  const { flow } = setup(new FakeBoard({ image: NEW }));
  await flow.connect();
  await flow.readMac();
  assert.equal(flow.state.screen, "found");
  assert.equal(flow.state.mac, "02:00:56:78:ab:12");
});

test("faults the camera logs while starting are kept for the user", async () => {
  const board = new FakeBoard({ log: ["camera=fail err=261 (continuing without the sensor)", "sd=none err=263"] });
  const { flow } = setup(board);
  await flow.connect();
  await flow.install();
  assert.deepEqual(flow.state.notes, ["camera", "sd"]);
});

// ---- the failures in section 3.2 -----------------------------------------

async function failure(board, options, steps = ["connect"]) {
  const { flow, serial } = setup(board, options);
  for (const step of steps) await flow[step]();
  return { id: flow.state.screen === "problem" ? flow.state.problem.id : flow.state.screen, flow, serial };
}

test("no Web Serial", () => {
  const flow = new Flow({ serial: undefined, manifestUrl: "https://example.test/firmware/manifest.json", get: host() });
  assert.equal(flow.state.problem.id, "no-web-serial");
});

test("no port chosen, then every port", async () => {
  const { id, flow, serial } = await failure(null);
  assert.equal(id, "no-port");
  await flow.connect({ all: true });
  assert.ok(serial.asked[0].filters.length);
  assert.deepEqual(serial.asked[1], {});
});

test("the OTG port", async () => {
  assert.equal((await failure(new FakeBoard({ vendor: 0x303a }))).id, "wrong-port");
});

test("a port that will not open: busy, or permissions on Linux", async () => {
  const openError = new DOMException("Failed to execute 'open' on 'SerialPort': Failed to open serial port.", "NetworkError");
  assert.equal((await failure(new FakeBoard({ openError }))).id, "cannot-open");
  assert.equal((await failure(new FakeBoard({ openError }), { linux: true })).id, "permission");
});

test("no download mode, then the BOOT button helps", async () => {
  const board = new FakeBoard({ noDownload: true });
  const { id, flow } = await failure(board, {}, ["connect", "install"]);
  assert.equal(id, "no-bootloader");
  board.noDownload = false;
  await flow.retry();
  assert.equal(flow.state.screen, "wifi");
});

test("fails partway, then a retry finishes", async () => {
  const board = new FakeBoard({ dieAfter: 2 });
  const { id, flow } = await failure(board, {}, ["connect", "install"]);
  assert.equal(id, "interrupted");
  assert.ok(flow.state.progress > 0 && flow.state.progress < 1);
  board.dieAfter = Infinity;
  await flow.retry();
  assert.equal(flow.state.screen, "wifi");
});

test("unplugged while installing", async () => {
  const { id, flow } = await failure(new FakeBoard({ unplugAfter: 2 }), {}, ["connect", "install"]);
  assert.equal(id, "interrupted");
  assert.equal(flow.retry, null, "it has to be chosen again");
});

test("unplugged on the Wi-Fi step", async () => {
  const board = new FakeBoard({ image: NEW });
  const { flow } = await failure(board, {}, ["connect", "wifi"]);
  board.unplug();
  await new Promise((resolve) => setTimeout(resolve, 50));
  assert.equal(flow.state.problem.id, "unplugged");
});

test("another chip, or too little flash: nothing written", async () => {
  for (const wrong of [{ chipId: 5 }, { flashId: 0x1640c8 }]) {
    const board = new FakeBoard(wrong);
    assert.equal((await failure(board, {}, ["connect", "install"])).id, "wrong-chip");
    assert.equal(board.blocks, 0);
  }
});

test("no firmware here, or a damaged download: nothing written", async () => {
  for (const [get, id] of [[host({ manifest: false }), "no-firmware"], [host({ sum: "wrong" }), "bad-firmware"], [host({ image: NEW.slice(0, 900), sum: false }), "bad-firmware"]]) {
    const board = new FakeBoard();
    assert.equal((await failure(board, { get }, ["connect", "install"])).id, id);
    assert.equal(board.blocks, 0);
  }
});

test("installed but silent", async () => {
  assert.equal((await failure(new FakeBoard({ noStart: true }), {}, ["connect", "install"])).id, "silent-after-install");
});

test("the agent prompt names the failure and the guide, and no network", () => {
  const prompt = agentPrompt(problem("no-bootloader", "Failed to connect with the device"));
  assert.match(prompt, /fixr\/SETUP\.md/);
  assert.match(prompt, /did not enter download mode/);
  assert.equal(classify(new Error("boom"), "talk").id, "unexpected");
});

test("a message waits for the one before it to finish sending", async () => {
  const sent = [];
  const port = { writable: new WritableStream({ write: async (b) => { await new Promise((r) => setTimeout(r, 30)); sent.push(b[0]); } }) };
  const link = new Link(port);
  await Promise.all([link.send(new Uint8Array([1])), link.send(new Uint8Array([2]))]);
  assert.deepEqual(sent, [1, 2]);
  assert.equal(port.writable.locked, false);
});
