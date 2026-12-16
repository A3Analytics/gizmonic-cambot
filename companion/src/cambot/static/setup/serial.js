// An open Web Serial port: the camera's log and Improv packets, at 115200.
import { Reader } from "./improv.js";

export const BAUD = 115200;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
// The port keeps working after these (a reset makes noise on the line).
const RECOVERABLE = ["BufferOverrunError", "BreakError", "FramingError", "ParityError"];

export class PortLost extends Error {
  constructor() { super("The USB connection was lost."); this.name = "PortLost"; }
}

// RTS holds the chip in reset and DTR pulls BOOT down, on the board's CH340.
export async function resetBoard(port) {
  await port.setSignals({ dataTerminalReady: false, requestToSend: true });
  await sleep(100);
  await port.setSignals({ dataTerminalReady: false, requestToSend: false });
}

export class Link {
  constructor(port) { this.port = port; this.listeners = new Set(); this.closing = false; }

  async open() {
    await this.port.open({ baudRate: BAUD, bufferSize: 4096 });
    // Both lines released together, so opening the port does not reset the camera.
    try {
      await this.port.setSignals({ dataTerminalReady: false, requestToSend: false });
    } catch (err) {
      await this.close(); // or the next try finds the port already open
      throw err;
    }
    this.reading = this.read();
  }

  async read() {
    const reader = new Reader();
    while (this.port.readable && !this.closing) {
      this.source = this.port.readable.getReader();
      try {
        for (;;) {
          const { value, done } = await this.source.read();
          if (done) break;
          const { packets, lines } = reader.feed(value);
          for (const line of lines) this.emit({ line });
          for (const packet of packets) this.emit({ packet });
        }
      } catch (err) {
        if (!RECOVERABLE.includes(err.name)) break;
      } finally {
        this.source.releaseLock();
      }
    }
    if (!this.closing) this.emit({ lost: new PortLost() });
  }

  emit(event) { for (const fn of [...this.listeners]) fn(event); }

  listen(fn) { this.listeners.add(fn); return () => this.listeners.delete(fn); }

  // One at a time: the camera can answer before the browser reports the write
  // as finished, and the port allows one writer.
  send(bytes) {
    const sent = (this.sending || Promise.resolve()).then(async () => {
      if (this.closing || !this.port.writable) throw new PortLost();
      const writer = this.port.writable.getWriter();
      try { await writer.write(bytes); } finally { writer.releaseLock(); }
    });
    this.sending = sent.catch(() => {});
    return sent;
  }

  async close() {
    if (this.closing) return;
    this.closing = true;
    try { await this.source?.cancel(); } catch { /* already gone */ }
    try { await this.reading; } catch { /* already gone */ }
    try { await this.port.close(); } catch { /* unplugged */ }
  }
}
