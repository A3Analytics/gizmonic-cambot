// The setup steps, without the page: which screen is showing and what each
// button does. page.js draws `state`; tests drive this with a fake port.
import { Improv, NoAnswer, STATE, parseSetupLink } from "./improv.js";
import { Link, resetBoard } from "./serial.js";
import { Flasher, loadImages, loadManifest } from "./flash.js";
import { JOIN_ERRORS, classify, problem } from "./problems.js";

// USB vendors of serial chips: CH340 (the camera's TTL port), Espressif (its
// OTG port, to say so), and CP210x, FTDI for other boards.
const FILTERS = [0x1a86, 0x303a, 0x10c4, 0x0403].map((usbVendorId) => ({ usbVendorId }));
const ESPRESSIF = 0x303a;

const TIMES = { ask: 1500, quiet: 5000, boot: 30000, rejoin: 20000, poll: 1000 };

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class Flow {
  // serial: navigator.serial. esptool: () => Promise of the esptool-js module.
  // manifestUrl: absolute. onChange(state) runs after every change.
  constructor({ serial, esptool, manifestUrl, linux = false, get = fetch, times = {}, onChange = () => {} }) {
    Object.assign(this, { serial, esptool, linux, get, onChange });
    this.times = { ...TIMES, ...times };
    this.state = {
      screen: serial ? "start" : "problem",
      problem: serial ? null : problem("no-web-serial"),
      firmware: null,   // the manifest, once loaded
      camera: null,     // {id, version, onWifi}
      mac: "",
      networks: null, scanning: false, joinError: "",
      progress: 0, canKeep: false,
      notes: [],        // hardware faults the camera logged while starting
      result: null,     // {link, ip, code, id}
    };
    this.manifest = loadManifest(manifestUrl, get).then(
      (m) => { this.set({ firmware: m }); return m; },
      (err) => { this.firmwareError = err; this.set({}); return null; });
    serial?.addEventListener?.("disconnect", (event) => {
      if (event.target === this.port) this.gone = true;
    });
  }

  set(change) { Object.assign(this.state, change); this.onChange(this.state); }

  async fail(err, stage, retry) {
    const linux = this.linux;
    await this.release();
    const known = this.gone && stage !== "write" ? problem("unplugged") : classify(err, stage, linux);
    this.retry = this.gone ? null : retry;
    this.set({ screen: "problem", problem: known });
  }

  async release() {
    const { link, flasher } = this;
    this.link = this.flasher = null;
    await link?.close();
    await flasher?.close();
  }

  // ---- connect ----------------------------------------------------------

  // Runs from a click: the browser shows its port list only then.
  async connect({ all = false } = {}) {
    let port;
    try {
      port = await this.serial.requestPort(all ? {} : { filters: FILTERS });
    } catch (err) {
      if (err.name === "NotFoundError") { // closed, or nothing to choose
        this.retry = null;
        return this.set({ screen: "problem", problem: problem("no-port") });
      }
      return this.fail(err, "open");
    }
    await this.release();
    this.port = port;
    this.gone = false;
    if (port.getInfo().usbVendorId === ESPRESSIF) {
      this.retry = null;
      return this.set({ screen: "problem", problem: problem("wrong-port") });
    }
    return this.check();
  }

  async open() {
    const link = new Link(this.port);
    await link.open();
    this.link = link;
    this.improv = new Improv(link);
    link.listen((event) => {
      if (event.lost && this.link === link && ["found", "wifi"].includes(this.state.screen)) this.fail(event.lost, "talk");
      if (event.line) this.note(event.line);
    });
  }

  note(line) {
    const { notes } = this.state;
    const add = (id) => { if (!notes.includes(id)) this.set({ notes: [...notes, id] }); };
    const mac = /wifi:mode : sta \(([0-9a-f:]{17})\)/.exec(line);
    if (mac) this.set({ mac: mac[1] });
    if (line.startsWith("boot=HELLO")) this.set({ notes: [] });
    else if (line.startsWith("camera=fail")) add("camera");
    else if (line.startsWith("sd=none")) add("sd");
    else if (/ psram_mb=0\b/.test(line)) add("psram");
  }

  // Asks until the camera answers. Waits longer while the board is starting
  // Cambot, and stops early on an empty board. Resolves to null for silence.
  async identify(wait) {
    const start = Date.now();
    let limit = wait;
    let empty = 0;
    const stop = this.link.listen(({ line = "" }) => {
      if (line.includes("boot=HELLO cambot")) limit = this.times.boot;
      if (line.includes("invalid header: 0xffffffff")) empty += 1;
    });
    try {
      while (Date.now() - start < limit && empty < 2) {
        try { return await this.improv.info(this.times.ask); } catch (err) {
          if (!(err instanceof NoAnswer)) throw err;
        }
      }
      return null;
    } finally { stop(); }
  }

  async check() {
    this.set({ screen: "checking", problem: null, camera: null, mac: "", notes: [], networks: null, joinError: "", result: null });
    try { await this.open(); } catch (err) { return this.fail(err, "open", () => this.check()); }
    try {
      const info = await this.identify(this.times.quiet);
      if (!info) { await this.release(); return this.set({ screen: "empty" }); }
      const { state } = await this.improv.state();
      return this.set({ screen: "found", camera: { id: info.id, version: info.version, onWifi: state === STATE.ON_WIFI } });
    } catch (err) { return this.fail(err, "talk", () => this.check()); }
  }

  // ---- install ----------------------------------------------------------

  async install() {
    this.set({ screen: "preparing", progress: 0 });
    const again = () => this.install();
    const manifest = await this.manifest;
    if (!manifest) return this.fail(this.firmwareError, "download");
    try { this.images ||= await loadImages(manifest, this.get); } catch (err) { return this.fail(err, "download", again); }
    await this.release();
    let board;
    try {
      this.flasher = new Flasher(this.port, await this.esptool());
      await this.flasher.connect();
      board = await this.flasher.inspect(this.images);
    } catch (err) { return this.fail(err, "bootloader", again); }
    this.set({ mac: board.mac, canKeep: board.canKeep });
    // Nothing is written before the user has seen what it erases.
    if (board.hasSettings) return this.set({ screen: "confirm" });
    return this.write(false);
  }

  async write(keepSettings) {
    this.set({ screen: "writing", progress: 0 });
    try {
      await this.flasher.write(this.images, keepSettings, (progress) => this.set({ progress }));
    } catch (err) { return this.fail(err, "write", () => this.install()); }
    return this.start(keepSettings);
  }

  // Leaves the bootloader without writing.
  async cancelInstall() {
    const { mac } = this.state;
    await this.leaveBootloader();
    await this.check();
    if (!this.state.mac) this.set({ mac });
  }

  async leaveBootloader() {
    try { await resetBoard(this.port); } catch { /* the next step reports a lost port */ }
    await this.release();
  }

  async start(keptSettings) {
    this.set({ screen: "restarting", notes: [] });
    await this.leaveBootloader();
    const again = () => this.start(keptSettings);
    try { await this.open(); } catch (err) { return this.fail(err, "open", again); }
    try {
      const info = await this.identify(this.times.boot);
      if (!info) {
        await this.release();
        this.retry = again;
        return this.set({ screen: "problem", problem: problem("silent-after-install") });
      }
      this.set({ camera: { id: info.id, version: info.version, onWifi: false } });
      if (keptSettings) {
        for (const end = Date.now() + this.times.rejoin; Date.now() < end; await sleep(this.times.poll)) {
          if ((await this.improv.state()).state === STATE.ON_WIFI) return this.useCurrentWifi();
        }
      }
      return this.wifi();
    } catch (err) { return this.fail(err, "talk", again); }
  }

  // ---- Wi-Fi ------------------------------------------------------------

  wifi() {
    this.set({ screen: "wifi", joinError: "", networks: null });
    return this.scan();
  }

  async scan() {
    if (this.state.scanning) return;
    this.set({ scanning: true });
    let networks = [];
    // An empty list is normal while the camera still tries an old network;
    // the name can be typed.
    try { networks = await this.improv.scan(); } catch { /* same as none found */ }
    this.set({ scanning: false, networks });
  }

  async join(ssid, password) {
    this.set({ screen: "joining", joinError: "" });
    try {
      return await this.finish(await this.improv.join(ssid, password));
    } catch (err) {
      const why = err.name === "JoinFailed" ? err.why : err instanceof RangeError ? "invalid" : "";
      if (why) return this.set({ screen: "wifi", joinError: JOIN_ERRORS[why] });
      return this.fail(err, "talk", () => this.check());
    }
  }

  // The camera is already on a network: get its address and a fresh code.
  async useCurrentWifi() {
    try {
      const { url } = await this.improv.state();
      return url ? await this.finish(url) : this.wifi();
    } catch (err) { return this.fail(err, "talk", () => this.check()); }
  }

  async finish(url) {
    const link = parseSetupLink(url);
    if (!link) throw new Error("The camera sent a setup link this page cannot read.");
    const { id } = this.state.camera;
    await this.release(); // other programs can use the port again
    this.set({ screen: "done", networks: null, result: { ...link, id } });
  }

  // The MAC address, for networks that register devices. Restarts the camera.
  async readMac() {
    this.set({ screen: "checking" });
    await this.release();
    let mac = "";
    try {
      this.flasher = new Flasher(this.port, await this.esptool());
      await this.flasher.connect();
      mac = await this.flasher.mac();
    } catch (err) { return this.fail(err, "bootloader", () => this.readMac()); }
    await this.leaveBootloader();
    await this.check();
    this.set({ mac });
  }
}
