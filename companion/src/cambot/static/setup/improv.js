// Improv Wi-Fi over USB serial (https://www.improv-wifi.com/serial/), version 1.
// The camera's side is firmware/components/improv. Packets share the port with
// the camera's log, so the reader hands back both. No DOM here: tested in node.

export const TYPE = { STATE: 1, ERROR: 2, RPC: 3, RESULT: 4 };
export const CMD = { WIFI: 1, STATE: 2, INFO: 3, SCAN: 4 };
export const STATE = { READY: 2, JOINING: 3, ON_WIFI: 4 };

const HEADER = [0x49, 0x4d, 0x50, 0x52, 0x4f, 0x56]; // "IMPROV"
const MAX_LINE = 2000;

export function packet(type, data) {
  const body = [...HEADER, 1, type, data.length, ...data];
  return Uint8Array.from([...body, body.reduce((a, b) => (a + b) & 0xff, 0)]);
}

export function rpc(cmd, payload = []) {
  return packet(TYPE.RPC, [cmd, payload.length, ...payload]);
}

// The strings in an RPC result: command, total length, then length + bytes each.
export function strings(data) {
  const out = [];
  const end = Math.min(2 + data[1], data.length);
  for (let i = 2; i < end; i += 1 + data[i]) {
    out.push(new TextDecoder().decode(data.slice(i + 1, i + 1 + data[i])));
  }
  return out;
}

export function wifiPayload(ssid, password) {
  const s = new TextEncoder().encode(ssid);
  const p = new TextEncoder().encode(password);
  if (!s.length || s.length > 32) throw new RangeError("ssid");
  if (p.length > 64) throw new RangeError("password");
  return [s.length, ...s, p.length, ...p];
}

// Splits the incoming bytes into packets and log lines.
export class Reader {
  constructor() { this.buf = []; this.line = []; }

  feed(bytes) {
    for (const b of bytes) this.buf.push(b);
    const packets = [];
    const lines = [];
    let i = 0;
    const text = (b) => {
      if (b === 10 || this.line.length >= MAX_LINE) {
        const line = new TextDecoder().decode(Uint8Array.from(this.line)).trim();
        if (line) lines.push(line);
        this.line = [];
      } else this.line.push(b);
    };
    while (i < this.buf.length) {
      const left = this.buf.length - i;
      let same = 0;
      while (same < HEADER.length && same < left && this.buf[i + same] === HEADER[same]) same += 1;
      if (same < HEADER.length && same < left) { text(this.buf[i++]); continue; }
      // A header, or the start of one at the end of the buffer.
      if (left < 9 || left < 10 + this.buf[i + 8]) {
        if (left >= 7 && this.buf[i + 6] !== 1) { text(this.buf[i++]); continue; }
        break;
      }
      const raw = this.buf.slice(i, i + 10 + this.buf[i + 8]);
      const sum = raw.slice(0, -1).reduce((a, b) => (a + b) & 0xff, 0);
      if (raw[6] !== 1 || sum !== raw[raw.length - 1]) { text(this.buf[i++]); continue; }
      packets.push({ type: raw[7], data: Uint8Array.from(raw.slice(9, -1)) });
      i += raw.length;
    }
    this.buf = this.buf.slice(i);
    return { packets, lines };
  }
}

export class NoAnswer extends Error {
  constructor() { super("The camera did not answer."); this.name = "NoAnswer"; }
}

// why: "not-found", "password", "security", "refused", "invalid" or "unknown".
export class JoinFailed extends Error {
  constructor(why) { super(`The camera could not join: ${why}`); this.name = "JoinFailed"; this.why = why; }
}

// Wi-Fi disconnect reasons the camera logs (fixr/SETUP.md, S5).
const REASONS = {
  201: "not-found", 212: "not-found",
  210: "security", 211: "security",
  2: "password", 15: "password", 202: "password", 204: "password",
  203: "refused",
};

// Talks Improv over a link with send(bytes) and listen(fn) -> stop(), where fn
// gets {packet}, {line} or {lost: error}.
export class Improv {
  constructor(link) { this.link = link; }

  // Sends bytes and collects until handle(event) returns something other than
  // undefined, which becomes the result.
  ask(bytes, handle, timeoutMs) {
    return new Promise((resolve, reject) => {
      let stop = () => {};
      const finish = (fn, value) => { clearTimeout(timer); stop(); fn(value); };
      const timer = setTimeout(() => finish(reject, new NoAnswer()), timeoutMs);
      stop = this.link.listen((event) => {
        if (event.lost) return finish(reject, event.lost);
        try {
          const value = handle(event);
          if (value !== undefined) finish(resolve, value);
        } catch (err) { finish(reject, err); }
      });
      this.link.send(bytes).catch((err) => finish(reject, err));
    });
  }

  info(timeoutMs = 1500) {
    return this.ask(rpc(CMD.INFO), ({ packet: p }) => {
      if (p?.type !== TYPE.RESULT || p.data[0] !== CMD.INFO) return undefined;
      const [name = "", version = "", chip = "", id = ""] = strings(p.data);
      return { name, version, chip, id };
    }, timeoutMs);
  }

  // {state, url}. Asking a camera that is on Wi-Fi makes a new setup code,
  // which replaces the last one.
  state(timeoutMs = 4000) {
    let state = 0;
    return this.ask(rpc(CMD.STATE), ({ packet: p }) => {
      if (p?.type === TYPE.STATE) {
        state = p.data[0];
        if (state !== STATE.ON_WIFI) return { state, url: "" };
      } else if (state && p?.type === TYPE.RESULT && p.data[0] === CMD.STATE) {
        return { state, url: strings(p.data)[0] || "" };
      }
      return undefined;
    }, timeoutMs);
  }

  // [{ssid, rssi, secured}], strongest first. Can be empty while the camera is
  // still trying to join an old network.
  scan(timeoutMs = 15000) {
    const nets = [];
    return this.ask(rpc(CMD.SCAN), ({ packet: p }) => {
      if (p?.type !== TYPE.RESULT || p.data[0] !== CMD.SCAN) return undefined;
      const [ssid, rssi, secured] = strings(p.data);
      if (ssid === undefined) return nets;
      nets.push({ ssid, rssi: Number(rssi), secured: secured === "YES" });
      return undefined;
    }, timeoutMs);
  }

  // The setup link. The camera keeps its old network if this one fails.
  join(ssid, password, timeoutMs = 50000) {
    let why = "unknown";
    let trying = false;
    return this.ask(rpc(CMD.WIFI, wifiPayload(ssid, password)), ({ packet: p, line }) => {
      if (line) {
        if (line.includes("improv=trying")) { trying = true; why = "unknown"; }
        if (line.includes("improv=join_failed")) trying = false;
        const m = trying && line.match(/wifi=disconnected reason=(\d+)/);
        if (m && REASONS[m[1]]) why = REASONS[m[1]];
        return undefined;
      }
      if (p.type === TYPE.ERROR && p.data[0]) throw new JoinFailed(p.data[0] === 3 ? why : "invalid");
      if (p.type === TYPE.RESULT && p.data[0] === CMD.WIFI) return strings(p.data)[0] || "";
      return undefined;
    }, timeoutMs);
  }
}

// "http://10.0.0.7/setup#code=ABC" -> {link, ip, code}, or null.
export function parseSetupLink(link) {
  const m = /^http:\/\/([0-9.]+)\/setup#code=([A-Z2-9]{12})$/.exec(link);
  return m && { link, ip: m[1], code: m[2] };
}
