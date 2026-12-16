// Puts a pretend board behind navigator.serial. See setup_preview.py.
import { FakeBoard, FakeSerial, fakeImage } from "./fake_board.js";

const networks = { Lab: "correct horse", Cafe: "" };
const slow = { networks, bootMs: 1500, joinMs: 2500 };
const old = fakeImage("v0.0.9");
const boards = {
  empty: () => new FakeBoard(slow),
  new: () => new FakeBoard({ ...slow, image: old }),
  "set-up": () => new FakeBoard({ ...slow, image: old, settings: { ssid: "Lab" } }),
  "old-layout": () => new FakeBoard({ ...slow, image: fakeImage("v0.0.1", 0x6000), settings: { ssid: "Lab" } }),
  faulty: () => new FakeBoard({ ...slow, log: ["camera=fail err=261", "sd=none err=263"] }),
  stuck: () => new FakeBoard({ ...slow, noDownload: true }),
  loose: () => new FakeBoard({ ...slow, unplugAfter: 400 }),
  otg: () => new FakeBoard({ ...slow, vendor: 0x303a }),
  none: () => null,
};
const which = new URLSearchParams(location.search).get("board") || "empty";
Object.defineProperty(navigator, "serial", { value: new FakeSerial(boards[which]()) });

// Small pretend firmware, whatever this checkout has in firmware/.
const realFetch = window.fetch;
window.fetch = async (url, ...rest) => {
  const name = String(url?.url || url).split("/setup/firmware/")[1];
  if (!name) return realFetch(url, ...rest);
  if (name === "manifest.json") return Response.json({ version: "v0.1.0", builds: [{ chipFamily: "ESP32-S3", parts: [{ path: "fw.bin", offset: 0 }] }] });
  return name === "fw.bin" ? new Response(fakeImage("v0.1.0")) : new Response("", { status: 404 });
};
