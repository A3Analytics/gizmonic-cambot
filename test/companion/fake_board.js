// A pretend Cambot board behind a pretend Web Serial port: the ESP32-S3 boot
// ROM and flasher stub that esptool-js talks to, a 16 MB flash, and the
// firmware's log and Improv answers. Used by setup_page.test.js in node and by
// setup_preview.py in a browser.
import { packet, Reader, strings } from "../../companion/src/cambot/static/setup/improv.js";
import { md5 } from "../../companion/src/cambot/static/setup/md5.js";

const FLASH_SIZE = 16 * 1024 * 1024;
const NVS = 0x9000;
const CODE = "ABCDEFGHJK23";
const le32 = (b, i) => (b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | (b[i + 3] << 24)) >>> 0;
const bytes32 = (v) => [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255];

// A small image laid out like package_release.py's merged file.
export function fakeImage(version = "v9.9.9", nvsSize = 0x10000) {
  const image = new Uint8Array(0x20000 + 40000).fill(0xff);
  image.set([0xe9, 1, 2, 3], 0);
  [[1, 2, NVS, nvsSize], [1, 0, 0x19000, 0x2000], [0, 0x10, 0x20000, 0x600000], [0, 0x11, 0x620000, 0x600000]]
    .forEach(([type, sub, at, size], i) => image.set([0xaa, 0x50, type, sub, ...bytes32(at), ...bytes32(size)], 0x8000 + i * 32));
  for (let i = 0, x = 1; i < 40000; i++) { x = (x * 48271) % 2147483647; image[0x20000 + i] = x >> 8; } // noise, so it does not compress away
  image[0x20000] = 0xe9;
  image.set(new Uint8Array(32), 0x20030);
  image.set(new TextEncoder().encode(version), 0x20030);
  return image;
}

export class FakeBoard {
  // networks: {name: password}. image and settings: what is on it already.
  // noDownload: ignores the reset lines' request for download mode.
  // dieAfter / unplugAfter: compressed blocks until it goes silent or away.
  constructor({ image = null, settings = null, networks = { Lab: "correct horse" }, noDownload = false, noStart = false,
    dieAfter = Infinity, unplugAfter = Infinity, openError = null, vendor = 0x1a86, chipId = 9, flashId = 0x1840c8,
    emptyScan = false, bootMs = 5, joinMs = 5, log = [] } = {}) {
    Object.assign(this, { networks, noDownload, noStart, dieAfter, unplugAfter, openError, vendor, chipId, flashId,
      emptyScan, bootMs, joinMs, log });
    this.flash = new Uint8Array(FLASH_SIZE).fill(0xff);
    if (image) this.flash.set(image);
    if (settings) this.save(settings);
    this.opened = false;
    this.codes = 0;
    this.blocks = 0;
    this.work = Promise.resolve();
    this.events = {};
    this.boot(false);
  }

  save(settings) { this.settings = settings; this.flash[NVS] = 1; }
  get hasSettings() { return this.flash[NVS] !== 0xff; }

  // ---- SerialPort -------------------------------------------------------
  getInfo() { return { usbVendorId: this.vendor, usbProductId: 0x7523 }; }

  async open({ baudRate }) {
    if (this.openError) throw this.openError;
    if (this.opened) throw new DOMException("The port is already open.", "InvalidStateError");
    if (baudRate !== 115200) throw new Error(`The CH340 link is used at 115200, not ${baudRate}`);
    this.opened = true;
    this.readable = new ReadableStream({ start: (c) => { this.out = c; }, cancel: () => { this.out = null; } });
    this.writable = new WritableStream({ write: (chunk) => this.receive(chunk) });
  }

  async close() {
    if (!this.opened) throw new DOMException("The port is already closed.", "InvalidStateError");
    if (this.readable?.locked || this.writable?.locked) throw new TypeError("Cannot close a locked port");
    this.opened = false;
    this.out = null;
  }

  async setSignals({ dataTerminalReady: dtr, requestToSend: rts }) {
    this.dtr = dtr ?? this.dtr;
    this.rts = rts ?? this.rts;
    const inReset = this.rts && !this.dtr;
    if (this.inReset && !inReset) this.boot(this.dtr && !this.rts && !this.noDownload);
    this.inReset = inReset;
  }

  send(data) { try { this.out?.enqueue(Uint8Array.from(data)); } catch { /* closing */ } }
  print(line) { this.send(new TextEncoder().encode(line + "\r\n")); }

  unplug() {
    this.mode = "gone";
    this.opened = false;
    try { this.out?.error(new DOMException("The device has been lost.", "NetworkError")); } catch { /* not reading */ }
    this.readable = this.writable = null;
    this.serial?.disconnected(this);
  }

  receive(chunk) {
    if (this.mode === "download") this.slip(chunk);
    else if (this.mode === "app") for (const p of this.reader.feed(chunk).packets) this.work = this.work.then(() => this.improv(p));
  }

  // ---- starting ---------------------------------------------------------
  boot(download) {
    clearTimeout(this.timer);
    this.mode = download ? "download" : "starting";
    this.stub = false;
    this.frame = null;
    this.print("ESP-ROM:esp32s3-20210327");
    if (download) return this.print("waiting for download");
    if (this.flash[0] !== 0xe9 || this.flash[0x20000] !== 0xe9 || this.noStart) {
      const again = () => { if (this.mode === "starting") { this.print("invalid header: 0xffffffff"); this.timer = setTimeout(again, 20); this.timer.unref?.(); } };
      return again();
    }
    this.version = new TextDecoder().decode(this.flash.slice(0x20030, 0x20050)).split("\0")[0];
    this.onWifi = false;
    this.timer = setTimeout(() => {
      this.print("boot=HELLO cambot fw=setup board=foriot_s3cam id=cambot-ab12");
      for (const line of this.log) this.print(line);
      this.reader = new Reader();
      this.mode = "app";
      this.onWifi = this.hasSettings && Boolean(this.settings?.ssid);
    }, this.bootMs);
    return undefined;
  }

  // ---- firmware: improv_serial.c ----------------------------------------
  result(cmd, list = []) {
    const body = list.flatMap((s) => { const b = new TextEncoder().encode(s); return [b.length, ...b]; });
    this.send([...packet(4, [cmd, body.length, ...body]), 10]);
  }

  link() { this.codes += 1; return `http://192.168.1.42/setup#code=${CODE}`; }

  async improv({ type, data }) {
    if (type !== 3) return;
    const state = () => this.send([...packet(1, [this.onWifi ? 4 : 2]), 10]);
    if (data[0] === 3) this.result(3, ["Cambot", this.version, "ESP32-S3", "cambot-ab12"]);
    if (data[0] === 2) { state(); if (this.onWifi) this.result(2, [this.link()]); }
    if (data[0] === 4) {
      if (!this.emptyScan) for (const [ssid, pw] of Object.entries(this.networks)) this.result(4, [ssid, "-52", pw ? "YES" : "NO"]);
      this.result(4);
    }
    if (data[0] !== 1) return;
    const [ssid, password] = strings(Uint8Array.from([0, data.length - 2, ...data.slice(2)]));
    this.send(packet(2, [0]));
    this.send(packet(1, [3]));
    this.print(`improv=trying ssid=${ssid}`);
    this.print("wifi=disconnected reason=8");
    await new Promise((resolve) => setTimeout(resolve, this.joinMs));
    if (this.networks[ssid] === password) {
      this.onWifi = true;
      this.save({ ssid });
      this.send(packet(1, [4]));
      this.result(1, [this.link()]);
      return;
    }
    this.print(`wifi=disconnected reason=${ssid in this.networks ? 15 : 201}`);
    this.print(`improv=join_failed ssid=${ssid}`);
    this.send(packet(2, [3]));
    state();
  }

  // ---- boot ROM and flasher stub ----------------------------------------
  slip(chunk) {
    for (const b of chunk) {
      if (b === 0xc0) {
        const frame = this.frame;
        this.frame = frame?.length ? null : [];
        if (frame?.length) this.work = this.work.then(() => this.command(frame));
      } else if (this.frame) {
        if (this.escaped) { this.frame.push(b === 0xdc ? 0xc0 : 0xdb); this.escaped = false; }
        else if (b === 0xdb) this.escaped = true;
        else this.frame.push(b);
      }
    }
  }

  reply(op, data = [], value = this.stub ? 0 : 1) {
    const raw = [1, op, 0, 0, ...bytes32(value), ...data, 0, 0, 0, 0];
    this.send([0xc0, ...raw.flatMap((b) => (b === 0xc0 ? [0xdb, 0xdc] : b === 0xdb ? [0xdb, 0xdd] : [b])), 0xc0]);
  }

  async command(frame) {
    const op = frame[1];
    const data = frame.slice(8);
    if (this.mode !== "download") return undefined;
    if (op === 0x08) { for (let i = 0; i < 8; i++) this.reply(op); return undefined; }
    if (op === 0x14) return this.reply(op, [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...bytes32(this.chipId), 0, 0, 0, 0]);
    if (op === 0x0a) return this.reply(op, [], this.register(le32(data, 0)));
    if (op === 0x06) {
      this.reply(op);
      this.stub = true;
      return this.send([0xc0, ...new TextEncoder().encode("OHAI"), 0xc0]);
    }
    if (op === 0x10) { this.writing = { size: le32(data, 0), at: le32(data, 12), chunks: [] }; return this.reply(op); }
    if (op === 0x11) {
      this.blocks += 1;
      if (this.blocks > this.unplugAfter) return this.unplug();
      if (this.blocks > this.dieAfter) { this.mode = "dead"; return undefined; }
      this.writing.chunks.push(Uint8Array.from(data.slice(16)));
      return this.reply(op);
    }
    if (op === 0x12) {
      const unzipped = new Blob(this.writing.chunks).stream().pipeThrough(new DecompressionStream("deflate"));
      const image = new Uint8Array(await new Response(unzipped).arrayBuffer());
      if (image.length !== this.writing.size) throw new Error("size");
      this.flash.set(image, this.writing.at);
      return this.reply(op);
    }
    if (op === 0x13) {
      const [at, size] = [le32(data, 0), le32(data, 4)];
      const hex = md5(this.flash.subarray(at, at + size));
      return this.reply(op, hex.match(/../g).map((h) => parseInt(h, 16)));
    }
    return this.reply(op); // memory writes, register writes, flash attach
  }

  register(at) {
    if (at === 0x60007044) return 0x56780000 + 0xab12; // MAC 02:00:56:78:ab:12
    if (at === 0x60007048) return 0x0200;
    if (at === 0x60002058) return this.flashId;
    return 0;
  }
}

// navigator.serial with one board plugged in. board null: the user closed the list.
export class FakeSerial extends EventTarget {
  constructor(board) {
    super();
    this.board = board;
    this.asked = [];
    if (board) board.serial = this;
  }

  async requestPort(options) {
    this.asked.push(options);
    if (!this.board) throw new DOMException("No port selected by the user.", "NotFoundError");
    return this.board;
  }

  disconnected(port) {
    const event = new Event("disconnect");
    Object.defineProperty(event, "target", { value: port });
    this.dispatchEvent(event);
  }
}
