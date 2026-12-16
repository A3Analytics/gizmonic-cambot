// Known failures and their fixes: docs/src/mvp-requirements.md, section 3.2.

const BOOT = "Hold BOOT, tap RST, release BOOT. Then try again.";
const GUIDE = "https://github.com/A3Analytics/gizmonic-cambot/blob/main/fixr/SETUP.md";

const PROBLEMS = {
  "no-web-serial": {
    title: "This browser cannot reach USB devices",
    why: "Firefox, Safari and phone browsers cannot use the camera's USB port.",
    fixes: ["Open this page in Chrome or Edge on a computer."],
  },
  "no-port": {
    title: "No camera was chosen",
    why: "The browser lists a camera only when the computer sees its USB port.",
    fixes: [
      "Try another USB cable. Many only charge.",
      "Use the port labeled TTL on the camera, not OTG.",
      { text: "Windows or an older Mac: install the CH340 driver, then plug the camera in again.",
        href: "https://www.wch-ic.com/downloads/category/67.html", link: "CH340 driver" },
    ],
  },
  "wrong-port": {
    title: "The cable is in the OTG port",
    why: "The camera has two USB-C ports, and setup works over the other one.",
    fixes: ["Move the cable to the port labeled TTL, then connect again."],
  },
  "cannot-open": {
    title: "The browser cannot open the USB port",
    why: "Another program or browser tab is probably using it.",
    fixes: ["Close serial monitors, the Arduino IDE and other tabs with this page.", "Unplug the camera and plug it in again."],
  },
  permission: {
    title: "Linux did not allow access to the USB port",
    why: "Your user is probably not in the dialout group. Another program using the port looks the same.",
    fixes: [
      { text: "Run this, then log out and back in:", code: "sudo usermod -aG dialout $USER" },
      "Close serial monitors and other tabs with this page.",
    ],
  },
  "no-bootloader": {
    title: "The camera did not enter download mode",
    why: "The USB port works, but the chip did not answer.",
    fixes: [BOOT, "If it still fails, try another cable or USB port."],
  },
  interrupted: {
    title: "The install stopped partway",
    why: "Usually a loose cable or an unpowered USB hub. The camera will not start until an install finishes, but it is not damaged.",
    fixes: ["Plug the cable straight into the computer.", "Try again. If it stops again, use another cable."],
  },
  unplugged: {
    title: "The USB connection was lost",
    why: "The camera was unplugged, or the cable is loose.",
    fixes: ["Plug the camera in again, then connect."],
  },
  "wrong-chip": {
    title: "This is not a Cambot board",
    why: "Cambot needs an ESP32-S3 with 16 MB of flash. Nothing was changed.",
    fixes: ["Check that you chose the camera's port, not another device."],
  },
  "no-firmware": {
    title: "This page has no firmware to install",
    why: "This copy was built without a firmware file. You can still set up Wi-Fi on a camera that has firmware.",
    fixes: ["Use the project's setup page, or the coding agent prompt below."],
  },
  "bad-firmware": {
    title: "The firmware download is damaged",
    why: "The file did not arrive whole, so nothing was installed.",
    fixes: ["Check the internet connection and try again."],
  },
  "silent-after-install": {
    title: "Installed, but the camera did not start",
    why: "The firmware was written and checked, but the camera has not answered yet.",
    fixes: ["Tap RST on the camera, wait 10 seconds, then try again."],
  },
  silent: {
    title: "The camera stopped answering",
    why: "It may be restarting.",
    fixes: ["Wait 10 seconds, then try again.", "If that does not help, tap RST on the camera."],
  },
  unexpected: {
    title: "Something went wrong",
    why: "This page does not know this failure.",
    fixes: ["Unplug the camera, plug it in again and reload the page."],
  },
};

export const problem = (id, detail = "") => ({ id, detail, ...PROBLEMS[id] });

// stage: "open", "bootloader", "write" or "talk". linux: the computer runs Linux.
export function classify(err, stage, linux = false) {
  const detail = String(err?.message || err);
  if (err?.name === "FirmwareError") return problem(err.code === "missing" ? "no-firmware" : "bad-firmware", detail);
  if (err?.name === "WrongBoard") return problem("wrong-chip", `Found: ${err.found}`);
  if (/^Unexpected(ChipId|ChipMagic)Error$/.test(err?.name)) return problem("wrong-chip", detail);
  if (/failed to open|already open|access denied/i.test(detail)) return problem(linux ? "permission" : "cannot-open", detail);
  if (stage === "write") return problem("interrupted", detail);
  if (err?.name === "PortLost" || /device has been lost|port is closed|disconnected/i.test(detail)) return problem("unplugged", detail);
  if (stage === "open") return problem(linux ? "permission" : "cannot-open", detail);
  if (stage === "bootloader") return problem("no-bootloader", detail);
  if (err?.name === "NoAnswer") return problem("silent", detail);
  return problem("unexpected", detail);
}

export const JOIN_ERRORS = {
  "not-found": "The camera cannot see that network. Check the name, and that it has a 2.4 GHz band: the camera cannot use 5 GHz.",
  password: "The network did not accept that password. Check it and try again.",
  security: "That network uses a security type the camera does not support. It needs WPA2 or WPA3 with one shared password.",
  refused: "The network refused the camera. It may only allow registered devices (give IT the camera's MAC address) or be full.",
  invalid: "The camera did not accept that name or password. A password has 8 to 64 characters.",
  unknown: "The camera could not join that network. Check the name and password, and that it is a 2.4 GHz network.",
};

// Path B: for a coding agent. Says which step failed, never any secret.
export function agentPrompt(failure) {
  return [
    "Set up my Gizmonic Cambot camera. It is connected to this computer by USB.",
    `Follow ${GUIDE} and start with its section 0, the rules for agents.`,
    "Flash the release firmware. Do not install ESP-IDF or build from source unless the guide leaves no other way.",
    "Ask me before erasing anything, and never print my Wi-Fi password.",
    ...(failure ? [`The browser setup page stopped at: ${failure.title}.${failure.detail ? ` (${failure.detail})` : ""}`] : []),
  ].join("\n");
}
