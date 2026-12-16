// Installs firmware over Web Serial with esptool-js (vendor/README.md says why
// that and not ESP Web Tools). Reads the manifest that
// firmware/tools/package_release.py writes, from this site, by relative path.
import { BAUD } from "./serial.js";
import { md5 } from "./md5.js";

export const CHIP = "ESP32-S3";
const TABLE_AT = 0x8000;
const TABLE_SIZE = 0xc00;
const MB = 1024 * 1024;

// code: "missing" (this copy of the page has no firmware) or "bad".
export class FirmwareError extends Error {
  constructor(code, message) { super(message); this.name = "FirmwareError"; this.code = code; }
}

// code: "wrong-chip" or "small-flash".
export class WrongBoard extends Error {
  constructor(code, found) { super(`Wrong board: ${found}`); this.name = "WrongBoard"; this.code = code; this.found = found; }
}

// ---- the release files --------------------------------------------------

export async function loadManifest(url, get = fetch) {
  let manifest;
  try {
    const resp = await get(url, { cache: "no-cache" });
    if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
    manifest = await resp.json(); // a host that answers 200 with a page ends here too
  } catch (err) {
    throw new FirmwareError("missing", `No firmware manifest: ${err.message}`);
  }
  const build = manifest.builds?.find((b) => b.chipFamily === CHIP);
  if (!build?.parts?.length || typeof manifest.version !== "string") {
    throw new FirmwareError("bad", `The manifest has no ${CHIP} build.`);
  }
  return { url, version: manifest.version, parts: build.parts };
}

// Downloads the parts, checks them against SHA256SUMS when the host has that
// file, and reads the partition table they carry.
export async function loadImages(manifest, get = fetch) {
  const sums = await checksums(new URL("SHA256SUMS", manifest.url), get);
  const parts = [];
  for (const { path, offset } of manifest.parts) {
    const url = new URL(path, manifest.url);
    let data;
    try {
      const resp = await get(url, { cache: "no-cache" });
      if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
      data = new Uint8Array(await resp.arrayBuffer());
    } catch (err) {
      throw new FirmwareError("bad", `Could not download ${path}: ${err.message}`);
    }
    const want = sums.get(path);
    if (want) {
      const got = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
      const hex = Array.from(got, (b) => b.toString(16).padStart(2, "0")).join("");
      if (hex !== want) throw new FirmwareError("bad", `${path} does not match its checksum.`);
    }
    parts.push({ address: offset, data });
  }
  const table = slice(parts, TABLE_AT, TABLE_SIZE);
  const partitions = table ? parseTable(table) : [];
  if (slice(parts, 0, 1)?.[0] !== 0xe9 || !partitions.length) {
    throw new FirmwareError("bad", "That file is not a whole Cambot firmware image.");
  }
  return { version: manifest.version, parts, table, partitions };
}

async function checksums(url, get) {
  const sums = new Map();
  try {
    const resp = await get(url, { cache: "no-cache" });
    if (!resp.ok) return sums;
    for (const line of (await resp.text()).split("\n")) {
      const m = /^([0-9a-f]{64}) [ *](\S+)$/.exec(line.trim());
      if (m) sums.set(m[2], m[1]);
    }
  } catch { /* optional; the chip's own MD5 still checks the write */ }
  return sums;
}

function slice(parts, at, size) {
  const part = parts.find((p) => p.address <= at && at + size <= p.address + p.data.length);
  return part && part.data.subarray(at - part.address, at - part.address + size);
}

// ESP-IDF partition table: 32-byte rows that start with AA 50.
export function parseTable(table) {
  const view = new DataView(table.buffer, table.byteOffset, table.byteLength);
  const rows = [];
  for (let i = 0; i + 32 <= table.length && view.getUint16(i) === 0xaa50; i += 32) {
    rows.push({
      type: table[i + 2], subtype: table[i + 3],
      offset: view.getUint32(i + 4, true), size: view.getUint32(i + 8, true),
    });
  }
  return rows;
}

// The settings partition (type data, subtype nvs).
const settingsOf = (partitions) => partitions.find((p) => p.type === 1 && p.subtype === 2);

// The same parts without the bytes from `skip`: a merged image has padding
// over the settings, and writing that would erase them.
export function without(parts, skip) {
  const end = skip.offset + skip.size;
  return parts.flatMap(({ address, data }) => {
    const stop = address + data.length;
    if (stop <= skip.offset || address >= end) return [{ address, data }];
    const out = [];
    if (address < skip.offset) out.push({ address, data: data.subarray(0, skip.offset - address) });
    if (stop > end) out.push({ address: end, data: data.subarray(end - address) });
    return out;
  });
}

// ---- the board ----------------------------------------------------------

export class Flasher {
  // esptool: the vendored esptool-js module.
  constructor(port, esptool) { this.port = port; this.esptool = esptool; }

  // Restarts the board into its bootloader.
  async connect() {
    const quiet = { clean() {}, write() {}, writeLine() {} };
    this.transport = new this.esptool.Transport(this.port, false);
    this.transport.trace = () => {}; // it logs to the console even with tracing off
    this.loader = new this.esptool.ESPLoader({
      transport: this.transport, baudrate: BAUD, romBaudrate: BAUD, terminal: quiet,
    });
    await this.loader.main();
  }

  async mac() { return (await this.loader.chip.readMac(this.loader)).toLowerCase(); }

  // What installing would do to this board. Throws WrongBoard.
  async inspect(images) {
    const chip = this.loader.chip.CHIP_NAME;
    if (chip !== CHIP) throw new WrongBoard("wrong-chip", chip);
    const size = await this.loader.detectFlashSize();
    const need = Math.max(...images.partitions.map((p) => p.offset + p.size));
    if (size && parseInt(size, 10) * (size.endsWith("KB") ? 1024 : MB) < need) {
      throw new WrongBoard("small-flash", size);
    }
    const nvs = settingsOf(images.partitions);
    const blank = md5(new Uint8Array(nvs.size).fill(0xff));
    const sameLayout = await this.loader.flashMd5sum(TABLE_AT, TABLE_SIZE) === md5(images.table);
    const hasSettings = await this.loader.flashMd5sum(nvs.offset, nvs.size) !== blank;
    return { mac: await this.mac(), hasSettings, canKeep: hasSettings && sameLayout };
  }

  // Writes the images and checks each with the chip's MD5. progress(0..1).
  async write(images, keepSettings, progress) {
    const nvs = settingsOf(images.partitions);
    const parts = without(images.parts, nvs);
    if (!keepSettings) parts.push({ address: nvs.offset, data: new Uint8Array(nvs.size).fill(0xff) });
    const total = parts.reduce((n, p) => n + p.data.length, 0);
    const before = parts.map((_, i) => parts.slice(0, i).reduce((n, p) => n + p.data.length, 0));
    await this.loader.writeFlash({
      fileArray: parts.map((p) => ({ address: p.address, data: p.data })),
      flashMode: "keep", flashFreq: "keep", flashSize: "keep",
      eraseAll: false, compress: true, calculateMD5Hash: md5,
      reportProgress: (i, sent, size) => progress((before[i] + parts[i].data.length * (sent / size)) / total),
    });
  }

  async close() {
    // esptool-js waits without a limit for a port that has gone away.
    const limit = new Promise((resolve) => setTimeout(resolve, 2000));
    await Promise.race([this.transport?.disconnect().catch(() => {}), limit]);
    try { await this.port.close(); } catch { /* already closed */ }
  }
}
