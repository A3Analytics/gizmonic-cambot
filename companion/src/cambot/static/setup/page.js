// Draws the setup steps (flow.js) and connects the buttons.
import { Flow } from "./flow.js";
import { agentPrompt } from "./problems.js";

const $ = (id) => document.getElementById(id);
const OTHER = "\0other"; // not a possible network name

const STEP = {
  start: "connect", checking: "connect", found: "connect", empty: "install", preparing: "install",
  confirm: "install", writing: "install", restarting: "install", wifi: "wifi", joining: "wifi", done: "done",
};
const NOTES = {
  camera: "The camera module did not start. Unplug the camera and reseat the module's flex cable.",
  sd: "No SD card was found. The camera needs one to record: unplug it, push the card in, and plug it back in.",
  psram: "This board has no working PSRAM, so it is not the board Cambot needs (N16R8).",
};

let inApp = false;
let shown = "";
let drawnNetworks;
let writeStart = 0;

const flow = new Flow({
  serial: navigator.serial,
  esptool: () => import("./vendor/esptool-js-0.7.1.js"),
  manifestUrl: new URL("firmware/manifest.json", document.baseURI).href,
  linux: /Linux/.test(navigator.userAgent) && !/Android/.test(navigator.userAgent),
  get: (...args) => fetch(...args),
  onChange: draw,
});

function draw(state) {
  const changed = state.screen !== shown;
  shown = state.screen;
  for (const el of document.querySelectorAll("[data-screen]")) el.hidden = el.dataset.screen !== state.screen;
  const step = STEP[state.screen];
  $("steps").hidden = !step;
  for (const li of $("steps").children) {
    if (li.dataset.step === step) li.setAttribute("aria-current", "step");
    else li.removeAttribute("aria-current");
  }
  ({ found: drawFound, empty: drawEmpty, confirm: drawConfirm, writing: drawWriting, wifi: drawWifi,
    done: drawDone, problem: drawProblem })[state.screen]?.(state, changed);
  if (changed) {
    if (state.screen !== "wifi" && state.screen !== "joining") clearPassword();
    document.querySelector(`[data-screen="${state.screen}"] h1`).focus();
  }
}

const version = (state) => (state.firmware ? ` ${state.firmware.version}` : "");

function drawFound(state) {
  const { id, version: current, onWifi } = state.camera;
  const same = current === state.firmware?.version;
  $("found-id").textContent = `Found ${id}`;
  $("found-state").textContent = `Firmware ${current}. ${onWifi ? "It is on Wi-Fi." : "It is not on Wi-Fi yet."}`;
  $("found-current").hidden = !onWifi;
  $("found-wifi").textContent = onWifi ? "Change network" : "Set up Wi-Fi";
  $("found-current").classList.toggle("btn-primary", onWifi);
  $("found-wifi").classList.toggle("btn-primary", !onWifi);
  $("found-install").hidden = !state.firmware;
  $("found-install").textContent = same ? `Reinstall firmware${version(state)}` : `Install firmware${version(state)}`;
  $("found-hint").textContent = state.firmware
    ? "Before installing, you choose whether to keep or erase the camera's settings." : "";
}

function drawEmpty(state) {
  $("empty-install").textContent = `Install firmware${version(state)}`;
  $("empty-hint").textContent = "Installing takes a few minutes. If the board has saved settings, you are asked before anything is erased.";
}

function drawConfirm(state) {
  $("confirm-keep").hidden = $("confirm-keep-go").hidden = !state.canKeep;
  $("confirm-erase").hidden = state.canKeep;
}

function drawWriting(state, changed) {
  if (changed) writeStart = Date.now();
  $("progress").value = state.progress;
  const gone = (Date.now() - writeStart) / 1000;
  const left = state.progress > 0.03 ? Math.ceil((gone / state.progress - gone) / 60) : 0;
  $("progress-text").textContent = `${Math.floor(state.progress * 100)}%` +
    (state.progress >= 1 ? ", checking" : left ? `, about ${left} min left` : "");
}

function drawNotes(list, notes) {
  list.replaceChildren(...notes.map((id) => item(NOTES[id])));
}

function item(text) {
  const li = document.createElement("li");
  li.append(text);
  return li;
}

function drawWifi(state, changed) {
  const { networks, scanning } = state;
  drawNotes($("wifi-notes"), state.notes);
  $("join-error").hidden = !state.joinError;
  $("join-error").textContent = state.joinError;
  if (networks !== drawnNetworks || !$("ssid-list").options.length) {
    const keep = $("ssid-list").value;
    drawnNetworks = networks;
    const option = (value, text) => new Option(text, value);
    $("ssid-list").replaceChildren(
      ...(networks || []).map((n) => option(n.ssid, n.ssid + (n.rssi < -75 ? " (weak)" : "") + (n.secured ? "" : " (open)"))),
      option(OTHER, "Type a name…"));
    if ([...$("ssid-list").options].some((o) => o.value === keep) && (keep !== OTHER || $("ssid").value)) $("ssid-list").value = keep;
  }
  $("ssid-field").hidden = $("ssid-list").value !== OTHER;
  $("scan").disabled = scanning;
  $("scan-note").textContent = scanning ? "Searching for networks…"
    : networks && !networks.length
      ? "The camera found no networks. It may still be busy with an old one: search again, or type the name."
      : networks ? "Only networks the camera can see are listed. If yours is missing, it may be 5 GHz only." : "";
  $("wifi-mac-known").hidden = !state.mac;
  $("wifi-mac-unknown").hidden = Boolean(state.mac);
  $("wifi-mac-value").textContent = state.mac;
  if (changed && state.joinError) setTimeout(() => $("password").focus());
}

function drawDone(state) {
  const { id, ip, code, link } = state.result;
  drawNotes($("done-notes"), state.notes);
  $("done-app").hidden = !inApp;
  $("done-web").hidden = inApp;
  $("done-id").textContent = id;
  $("done-ip").textContent = ip;
  $("done-name").textContent = `${id}.local`;
  $("done-code").textContent = code;
  $("done-link").textContent = link;
  $("done-mac").textContent = state.mac || "Not read";
}

function drawProblem(state) {
  const p = state.problem;
  $("problem-title").textContent = p.title;
  $("problem-why").textContent = p.why;
  $("problem-fixes").replaceChildren(...p.fixes.map((fix) => {
    if (typeof fix === "string") return item(fix);
    const li = item(`${fix.text} `);
    if (fix.code) li.append(Object.assign(document.createElement("code"), { textContent: fix.code }));
    if (fix.href) li.append(Object.assign(document.createElement("a"), { href: fix.href, textContent: fix.link, target: "_blank", rel: "noreferrer" }));
    return li;
  }));
  const usable = p.id !== "no-web-serial";
  $("problem-retry").hidden = !flow.retry;
  $("problem-connect").hidden = !usable;
  $("problem-connect").classList.toggle("btn-primary", !flow.retry);
  $("problem-all").hidden = p.id !== "no-port";
  $("problem-detail").textContent = p.detail ? `Details: ${p.detail}` : "";
  $("agent-prompt").textContent = agentPrompt(p);
  $("agent").open = !usable;
}

// ---- actions --------------------------------------------------------------

function clearPassword() {
  $("password").value = "";
  $("show-password").checked = false;
  $("password").type = "password";
}

const actions = {
  connect: () => flow.connect(),
  "connect-all": () => flow.connect({ all: true }),
  check: () => flow.check(),
  current: () => flow.useCurrentWifi(),
  wifi: () => flow.wifi(),
  scan: () => flow.scan(),
  mac: () => flow.readMac(),
  install: () => flow.install(),
  keep: () => flow.write(true),
  erase: () => flow.write(false),
  cancel: () => flow.cancelInstall(),
  retry: () => flow.retry?.(),
  restart: () => flow.set({ screen: "start", result: null, mac: "", notes: [] }),
  // The app reads this once and removes it. It stays in this tab, out of the
  // address bar and the browser history.
  handover: () => {
    const { link, id } = flow.state.result;
    sessionStorage.setItem("cambot.setup", JSON.stringify({ link, id }));
    location.assign("../");
  },
};

document.addEventListener("click", async (event) => {
  const button = event.target.closest("button");
  if (button?.dataset.do) actions[button.dataset.do]();
  if (button?.dataset.copy) {
    const label = button.textContent;
    try {
      await navigator.clipboard.writeText($(button.dataset.copy).textContent);
      button.textContent = "Copied";
    } catch { button.textContent = "Select and copy it"; }
    setTimeout(() => { button.textContent = label; }, 1500);
  }
});

$("ssid-list").addEventListener("change", () => {
  draw(flow.state);
  if ($("ssid-list").value === OTHER) $("ssid").focus();
});
$("show-password").addEventListener("change", (event) => {
  $("password").type = event.target.checked ? "text" : "password";
});
$("wifi-form").addEventListener("submit", (event) => {
  event.preventDefault();
  const listed = $("ssid-list").value;
  const ssid = listed === OTHER ? $("ssid").value : listed;
  if (!ssid) return $("ssid").focus();
  $("joining-ssid").textContent = ssid;
  return flow.join(ssid, $("password").value);
});

window.addEventListener("beforeunload", (event) => {
  if (flow.state.screen === "writing") event.preventDefault();
});

// The companion serves this same page at http://127.0.0.1:<port>/setup/.
async function findApp() {
  if (!["127.0.0.1", "localhost"].includes(location.hostname)) return;
  try {
    const resp = await fetch(new URL("../api/app", document.baseURI), { headers: { "X-Cambot-Client": "1" } });
    inApp = resp.ok && typeof (await resp.json()).version === "string";
  } catch { /* some other local server */ }
  $("to-app").hidden = !inApp;
  draw(flow.state);
}

draw(flow.state);
findApp();
