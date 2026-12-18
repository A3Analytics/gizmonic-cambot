// Cambot companion UI. Plain JS, no build step.
//
// Camera calls go to `${cameraBase(id)}/api/v1/...`. In the companion the
// base is /cam/<id>; if the camera serves this bundle itself (A-14) it is "".
"use strict";

const POLL_MS = 2000;       // live view refresh (mvp-requirements F-11)
const STALE_MS = 8000;      // older than this: show the frame as stale
const SLOW_MS = 4000;       // a frame request this slow: say the camera may be busy
const HEADERS = { "X-Cambot-Client": "1" };

const $ = (id) => document.getElementById(id);

const state = {
  cameras: [],
  selected: localStorage.getItem("cambot.selected") || "",
  page: ["timeline", "scene"].includes(localStorage.getItem("cambot.page")) ? localStorage.getItem("cambot.page") : "live",
  live: {
    timer: 0, url: "", lastOk: 0, inFlight: false, token: 0,
    // The user paused the live view (kept across reloads); the camera then
    // gets no frame requests from this page.
    paused: localStorage.getItem("cambot.livePaused") === "1",
  },
};

function cameraBase(id) {
  return `/cam/${encodeURIComponent(id)}`;
}

async function api(path, options = {}) {
  const resp = await fetch(path, {
    ...options,
    headers: { ...HEADERS, ...(options.headers || {}) },
  });
  let data = null;
  try { data = await resp.json(); } catch { /* not JSON */ }
  if (!resp.ok) {
    const err = new Error((data && data.error) || `Request failed (HTTP ${resp.status}).`);
    err.code = (data && data.code) || "";
    err.status = resp.status;
    throw err;
  }
  return data;
}

// ---- camera list -------------------------------------------------------

async function loadCameras() {
  try {
    const data = await api("/api/cameras");
    state.cameras = data.cameras;
  } catch (err) {
    state.cameras = [];
  }
  if (!state.cameras.some((c) => c.id === state.selected)) {
    state.selected = state.cameras.length ? state.cameras[0].id : "";
  }
  renderCameras();
  renderMain();
}

function renderCameras() {
  const list = $("camera-list");
  list.replaceChildren();
  for (const cam of state.cameras) {
    const li = document.createElement("li");
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "camera-item";
    btn.setAttribute("aria-current", String(cam.id === state.selected));
    const dot = document.createElement("span");
    dot.className = "dot " + (cam.online ? "on" : "off");
    dot.title = cam.online ? "Online"
      : cam.searching ? "Not answering. Looking for it on the network…" : "Not answering";
    const text = document.createElement("span");
    text.textContent = cam.name;
    const host = document.createElement("span");
    host.className = "host";
    host.textContent = cam.host;
    text.append(host);
    btn.append(dot, text);
    btn.addEventListener("click", () => select(cam.id));
    li.append(btn);
    list.append(li);
  }
}

function select(id) {
  state.selected = id;
  localStorage.setItem("cambot.selected", id);
  renderCameras();
  renderMain();
}

function renderMain() {
  const cam = state.cameras.find((c) => c.id === state.selected);
  $("empty").hidden = Boolean(cam);
  $("tabs").hidden = !cam;
  $("live").hidden = !cam || state.page !== "live";
  $("timeline").hidden = !cam || state.page !== "timeline";
  $("scene").hidden = !cam || state.page !== "scene";
  for (const tab of document.querySelectorAll(".tab")) {
    tab.setAttribute("aria-current", String(tab.dataset.page === state.page));
  }
  stopLive();
  Timeline.stop();
  Scene.stop();
  if (!cam) return;
  if (state.page === "timeline") {
    Timeline.show(cam);
    return;
  }
  if (state.page === "scene") {
    Scene.show(cam);
    return;
  }
  $("live-name").textContent = cam.name;
  showLiveHost(cam);
  loadOrientation(cam);
  Masking.show(cam);
  startLive(cam);
}

function showPage(page) {
  if (state.page === page) return;
  state.page = page;
  localStorage.setItem("cambot.page", page);
  renderMain();
}

// ---- orientation -------------------------------------------------------

async function loadOrientation(cam) {
  const select = $("orientation");
  select.disabled = true;
  try {
    const data = await api(`${cameraBase(cam.id)}/api/v1/orientation`, { cache: "no-store" });
    if (state.selected !== cam.id) return;
    select.value = data.orientation;
    select.dataset.current = data.orientation;
    select.disabled = false;
  } catch {
    /* camera offline; the menu stays disabled until it is selected again */
  }
}

async function setOrientation() {
  const select = $("orientation");
  const id = state.selected;
  const wanted = select.value;
  select.disabled = true;
  try {
    const data = await api(`${cameraBase(id)}/api/v1/orientation`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ orientation: wanted }),
    });
    select.value = data.orientation;
    select.dataset.current = data.orientation;
  } catch (err) {
    select.value = select.dataset.current || "rotate180";
    showFrameState(`Could not change the orientation: ${err.message}`);
  } finally {
    if (state.selected === id) select.disabled = false;
  }
}

function showLiveHost(cam) {
  $("live-host").textContent = cam.fw ? `${cam.host} · firmware ${cam.fw}` : cam.host;
}

// ---- live view ---------------------------------------------------------

function startLive(cam) {
  const live = state.live;
  live.token += 1;
  live.lastOk = 0;
  Picture.clear($("frame"));
  $("privacy-pill").hidden = true;
  $("updated").textContent = "";
  $("frame-wrap").classList.remove("preempted");
  showPauseButton();
  if (live.paused) return showUserPaused();
  showFrameState("Connecting…");
  runLive(cam);
}

function runLive(cam) {
  const live = state.live;
  live.token += 1;
  const token = live.token;
  const tick = async () => {
    if (token !== live.token) return;
    // A hidden tab pulls nothing, so the camera does no work for it.
    if (document.visibilityState === "visible") await fetchFrame(cam, token);
    if (token === live.token) live.timer = setTimeout(tick, POLL_MS);
  };
  tick();
}

function stopLive() {
  const live = state.live;
  live.token += 1;
  clearTimeout(live.timer);
}

// ---- pause / resume ----------------------------------------------------

function setLivePaused(paused) {
  const live = state.live;
  live.paused = paused;
  localStorage.setItem("cambot.livePaused", paused ? "1" : "0");
  showPauseButton();
  const cam = state.cameras.find((c) => c.id === state.selected);
  if (!cam || state.page !== "live") return;
  if (paused) {
    stopLive();
    showUserPaused();
  } else {
    $("frame-wrap").classList.remove("paused");
    showFrameState(live.lastOk ? "" : "Connecting…");
    runLive(cam);
  }
}

function showPauseButton() {
  const btn = $("live-pause");
  btn.textContent = state.live.paused ? "Resume live view" : "Pause live view";
  btn.setAttribute("aria-pressed", String(state.live.paused));
}

function showUserPaused() {
  $("frame-wrap").classList.add("paused");
  $("frame-wrap").classList.remove("preempted");
  showFrameState("Live view paused", { resume: true });
}

// What the camera named in its "paused" reply (X-Cambot-Live: paused).
const BUSY_WITH = {
  frame: "a recorded picture",
  clip: "a clip",
  noul_test: "a noul test",
  mcp: "an assistant or history-sync request",
};

function preemptedMessage(request) {
  const what = BUSY_WITH[request || ""];
  return "Live view paused while the camera answers another request" +
    (what ? ` (${what})` : "") + ". It resumes on its own.";
}

async function fetchFrame(cam, token) {
  const live = state.live;
  // The camera answers one slow request at a time; older firmware cannot say
  // it is busy, so a long wait gets a message instead of a frozen picture.
  const slow = setTimeout(() => {
    if (token === live.token && live.lastOk) {
      showFrameState("Waiting for the camera. It may be busy with another request.");
    }
  }, SLOW_MS);
  try {
    const resp = await fetch(`${cameraBase(cam.id)}/api/v1/frame.jpg`, { headers: HEADERS, cache: "no-store" });
    if (token !== live.token) return;
    if (resp.status === 503 && resp.headers.get("X-Cambot-Live") === "paused") {
      // Another request has priority on the camera; poll again as usual.
      let data = {};
      try { data = await resp.json(); } catch { /* body not JSON */ }
      if (token !== live.token) return;
      $("frame-wrap").classList.add("preempted");
      showFrameState(preemptedMessage(data.request));
      setOnline(cam.id, true);
      return;
    }
    if (!resp.ok) {
      let message = `The camera answered HTTP ${resp.status}.`;
      try { message = (await resp.json()).error || message; } catch { /* body not JSON */ }
      if (resp.status === 401) message = "The camera no longer accepts this computer\u2019s token (it may have been revoked). Forget the camera and add it again.";
      throw new Error(message);
    }
    const blob = await resp.blob();
    if (token !== live.token) return;
    const url = URL.createObjectURL(blob);
    try {
      if (!await Picture.swap($("frame"), url) || token !== live.token) {
        URL.revokeObjectURL(url);
        return;
      }
    } catch (err) {
      URL.revokeObjectURL(url);
      throw err;
    }
    if (live.url) URL.revokeObjectURL(live.url);
    live.url = url;
    live.lastOk = Date.now();
    $("frame-wrap").classList.remove("preempted");
    showPrivacy(resp.headers.get("X-Cambot-Privacy"));
    showFrameState("");
    setOnline(cam.id, true);
  } catch (err) {
    if (token !== live.token) return;
    setOnline(cam.id, false);
    $("frame-wrap").classList.remove("preempted");
    showFrameState(live.lastOk ? "Not answering. Showing the last frame." : err.message);
  } finally {
    clearTimeout(slow);
    if (token === live.token) updateAge();
  }
}

function setOnline(id, online) {
  const cam = state.cameras.find((c) => c.id === id);
  if (cam && cam.online !== online) {
    cam.online = online;
    renderCameras();
  }
}

function showFrameState(message, { resume = false } = {}) {
  $("frame-state-text").textContent = message;
  $("live-resume").hidden = !resume;
  $("frame-state").hidden = !message;
}

const PRIVACY = {
  pass: ["No faces found", "ok"],
  clear: ["No faces found", "ok"],
  masked: ["Faces masked", "ok"],
  whole: ["Whole frame masked", "warn"],
  off: ["Face masking off", "warn"],
};

function showPrivacy(value) {
  const pill = $("privacy-pill");
  const entry = PRIVACY[value || ""];
  if (!entry) { pill.hidden = true; return; }
  pill.textContent = entry[0];
  pill.className = "pill " + entry[1];
  pill.hidden = false;
}

function updateAge() {
  const last = state.live.lastOk;
  const wrap = $("frame-wrap");
  if (!last) { $("updated").textContent = ""; wrap.classList.remove("stale"); return; }
  const secs = Math.round((Date.now() - last) / 1000);
  $("updated").textContent = secs <= 1 ? "Updated just now" : `Updated ${secs} s ago`;
  wrap.classList.toggle("stale", Date.now() - last > STALE_MS);
}

// ---- add / forget ------------------------------------------------------

function openAdd(host = "") {
  if ($("setup-dialog").open) closeSetup();
  $("add-host").value = host;
  $("add-password").value = "";
  $("add-error").hidden = true;
  $("add-needs-setup").hidden = true;
  $("add-dialog").showModal();
  (host ? $("add-password") : $("add-host")).focus();
  scan();
}

async function scan() {
  const list = $("found-list");
  const note = (text) => {
    const li = document.createElement("li");
    li.className = "note";
    li.textContent = text;
    list.replaceChildren(li);
  };
  note("Searching…");
  $("rescan").disabled = true;
  try {
    const data = await api("/api/discover");
    if (!data.available) {
      note("Automatic search is not installed. Enter the address below.");
      return;
    }
    const fresh = data.cameras.filter((c) => !c.saved);
    if (!fresh.length) {
      note("No new cameras found. Enter the camera's address below.");
      return;
    }
    // New cameras first: they are the ones that need something done.
    fresh.sort((a, b) => Number(a.configured !== false) - Number(b.configured !== false));
    list.replaceChildren();
    for (const cam of fresh) {
      const li = document.createElement("li");
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "found-item";
      const name = document.createElement("span");
      name.textContent = cam.name;
      const meta = document.createElement("span");
      meta.className = "found-meta";
      const host = document.createElement("small");
      host.textContent = cam.host;
      meta.append(host);
      const isNew = cam.configured === false;
      if (isNew || cam.configured === true) {
        const tag = document.createElement("span");
        tag.className = isNew ? "tag" : "tag tag-quiet";
        tag.textContent = isNew ? "New, needs setup" : "Set up, needs its password";
        meta.prepend(tag);
        btn.title = isNew ? "Set up this camera" : "Add this camera with its admin password";
      }
      btn.append(name, meta);
      btn.addEventListener("click", () => {
        if (isNew) return openSetup(cam.host);
        $("add-host").value = cam.host;
        $("add-password").focus();
      });
      li.append(btn);
      list.append(li);
    }
  } catch (err) {
    note(err.message);
  } finally {
    $("rescan").disabled = false;
  }
}

async function submitAdd(event) {
  event.preventDefault();
  const button = $("add-submit");
  const error = $("add-error");
  error.hidden = true;
  button.disabled = true;
  button.textContent = "Connecting…";
  try {
    const cam = await api("/api/cameras", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ host: $("add-host").value, password: $("add-password").value }),
    });
    $("add-password").value = "";
    $("add-dialog").close();
    state.selected = cam.id;
    localStorage.setItem("cambot.selected", cam.id);
    await loadCameras();
  } catch (err) {
    error.textContent = err.message;
    error.hidden = false;
    $("add-needs-setup").hidden = err.code !== "not_configured";
  } finally {
    button.disabled = false;
    button.textContent = "Add camera";
  }
}

// ---- first-run setup (A-5) ----------------------------------------------
//
// The setup code and password live only in the form fields. They are sent
// once to /api/cameras/setup and the fields are cleared; nothing is logged or
// kept in localStorage.

const CODE_RE = /^[A-HJ-NP-Z2-9]{12}$/;
const PASSWORD_RE = /^[!-~]{10,64}$/;

function laptopTimeZone() {
  try { return Intl.DateTimeFormat().resolvedOptions().timeZone || ""; } catch { return ""; }
}

// "http://10.0.0.7/setup#code=ABCD..." or the bare code -> {code, host}.
function parseSetupInput(raw) {
  const value = raw.trim();
  let host = "";
  let code = value;
  const m = value.match(/code=([^&\s]*)/);
  if (m) code = m[1];
  if (value.includes("://")) {
    try { host = new URL(value).host; } catch { /* not a URL */ }
  }
  code = code.replace(/[\s-]/g, "").toUpperCase();
  return { code, host };
}

function setupProof() {
  return $("proof-boot").checked ? "boot" : "code";
}

function showProof() {
  const boot = setupProof() === "boot";
  $("setup-code").disabled = boot;
  $("boot-hint").hidden = !boot;
}

function clearSecrets() {
  for (const id of ["setup-code", "setup-password", "setup-confirm"]) $(id).value = "";
}

// mode "reset": replace the password of a camera that is already set up.
// Only a BOOT press can do that, so the code option is hidden.
function openSetup(host = "", mode = "setup") {
  if ($("add-dialog").open) $("add-dialog").close();
  const reset = mode === "reset";
  $("setup-form").dataset.mode = mode;
  clearSecrets();
  $("setup-host").value = host;
  $("setup-title").textContent = reset ? "Reset the camera password" : "Set up a new camera";
  $("setup-lead").hidden = reset;
  $("reset-lead").hidden = !reset;
  $("proof-code-option").hidden = reset;
  $("setup-code").hidden = reset;
  $("setup-submit").textContent = reset ? "Reset password" : "Set up camera";
  $(reset ? "proof-boot" : "proof-code").checked = true;
  showProof();
  $("setup-error").hidden = true;
  $("setup-is-configured").hidden = true;
  $("setup-form").hidden = false;
  $("details-form").hidden = true;
  $("setup-dialog").showModal();
  (host ? (reset ? $("setup-password") : $("setup-code")) : $("setup-host")).focus();
}

// The setup page (/setup/) leaves the link of a camera that just joined Wi-Fi
// in this tab's storage. Read it once, then ask for the camera's password (S-11).
async function takeHandover() {
  let handed = null;
  try { handed = JSON.parse(sessionStorage.getItem("cambot.setup")); } catch { /* not ours */ }
  sessionStorage.removeItem("cambot.setup");
  const { host } = parseSetupInput(String(handed?.link || ""));
  if (!host) return;
  openSetup(host);
  $("setup-code").value = handed.link;
  $("setup-password").focus();
  const error = $("setup-error");
  let found = null;
  for (let i = 0; i < 3 && !found; i++) { // it joined a moment ago
    try { found = await api(`/api/probe?host=${encodeURIComponent(host)}`); } catch { /* not yet */ }
  }
  if (!$("setup-dialog").open || $("setup-host").value !== host) return; // the user moved on
  if (!found || found.id !== handed.id) {
    error.textContent = "The camera joined Wi-Fi, but this computer cannot reach it. Put both on the same network. " +
      "Some guest and office networks keep devices apart; those do not work.";
    error.hidden = false;
    return;
  }
  if (!found.configured) return;
  if (!found.saved) return openAdd(host); // set up before: it needs its password
  closeSetup();
  await loadCameras();
  select(found.id);
}

function isReset() {
  return $("setup-form").dataset.mode === "reset";
}

function closeSetup() {
  clearSecrets();
  $("setup-dialog").close();
}

function onCodeInput() {
  const { host } = parseSetupInput($("setup-code").value);
  if (host && !$("setup-host").value.trim()) $("setup-host").value = host;
}

function setupProblem() {
  if (!$("setup-host").value.trim()) return "Enter the camera's address.";
  if (setupProof() === "code") {
    const { code } = parseSetupInput($("setup-code").value);
    if (!code) return "Paste the setup link or type the setup code, or choose the BOOT button.";
    if (!CODE_RE.test(code)) return "That is not a setup code. It has 12 letters and digits; paste the whole setup link if you have it.";
  }
  const pw = $("setup-password").value;
  if (pw.includes(" ")) return "The password cannot contain spaces.";
  if (pw.length < 10 || pw.length > 64) return "The password needs 10 to 64 characters.";
  if (!PASSWORD_RE.test(pw)) return "Use only letters, digits and punctuation that can be typed on a US keyboard.";
  if (pw !== $("setup-confirm").value) return "The two passwords are not the same.";
  return "";
}

async function submitSetup(event) {
  event.preventDefault();
  const error = $("setup-error");
  const button = $("setup-submit");
  error.hidden = true;
  $("setup-is-configured").hidden = true;
  const problem = setupProblem();
  if (problem) {
    error.textContent = problem;
    error.hidden = false;
    return;
  }
  const body = { host: $("setup-host").value, password: $("setup-password").value };
  if (setupProof() === "boot") body.boot = true;
  else body.code = parseSetupInput($("setup-code").value).code;
  if (isReset()) body.reset = true;
  button.disabled = true;
  button.textContent = isReset() ? "Resetting…" : "Setting up…";
  try {
    const cam = await api("/api/cameras/setup", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
    clearSecrets();
    state.selected = cam.id;
    localStorage.setItem("cambot.selected", cam.id);
    showDetails(cam);
    loadCameras();
  } catch (err) {
    error.textContent = err.message;
    error.hidden = false;
    $("setup-is-configured").hidden = err.code !== "configured";
    if (err.code === "password") $("setup-password").focus();
    else if (err.code === "code" || err.code === "code_format") $("setup-code").focus();
  } finally {
    body.password = "";
    button.disabled = false;
    button.textContent = isReset() ? "Reset password" : "Set up camera";
  }
}

function showDetails(cam) {
  $("setup-form").hidden = true;
  $("details-form").hidden = false;
  $("details-form").dataset.id = cam.id;
  $("details-id").textContent = cam.id;
  $("details-name").value = cam.name || cam.id;
  $("details-tz").value = laptopTimeZone();
  $("details-error").hidden = true;
  $("details-notice").hidden = true;
  $("details-submit").textContent = "Save";
  $("details-submit").dataset.done = "";
  $("details-skip").hidden = false;
  fillTimeZones(cam.id);
  $("details-name").select(); // typing replaces the serial name
}

// The camera knows only the zones it lists; fall back to the browser's list
// for firmware without /api/v1/timezones.
async function fillTimeZones(id) {
  const list = $("tz-list");
  let zones = [];
  try {
    const resp = await fetch(`${cameraBase(id)}/api/v1/timezones`);
    if (resp.ok) zones = (await resp.json()).zones || [];
  } catch (err) { /* use the browser's list */ }
  if (!zones.length && Intl.supportedValuesOf) zones = Intl.supportedValuesOf("timeZone");
  list.replaceChildren(...zones.map((zone) => {
    const opt = document.createElement("option");
    opt.value = zone;
    return opt;
  }));
}

async function submitDetails(event) {
  event.preventDefault();
  const button = $("details-submit");
  if (button.dataset.done) return closeSetup();
  const error = $("details-error");
  const notice = $("details-notice");
  error.hidden = true;
  notice.hidden = true;
  button.disabled = true;
  try {
    const id = $("details-form").dataset.id;
    const result = await api(`/api/cameras/${encodeURIComponent(id)}/details`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ name: $("details-name").value, tz: $("details-tz").value }),
    });
    await loadCameras();
    if (result.camera === "saved" || result.camera === "unchanged") return closeSetup();
    notice.textContent = result.camera === "later"
      ? "Name saved in this app. This camera\u2019s firmware is too old to take settings from the app, so its time zone was not changed."
      : `Name saved in this app. The camera did not take the settings: ${result.message}`;
    notice.hidden = false;
    button.textContent = "Done";
    button.dataset.done = "1";
    $("details-skip").hidden = true;
  } catch (err) {
    error.textContent = err.message;
    error.hidden = false;
  } finally {
    button.disabled = false;
  }
}

async function forget() {
  const cam = state.cameras.find((c) => c.id === state.selected);
  if (!cam) return;
  if (!confirm(`Forget ${cam.name}? The camera keeps recording; this computer stops showing it.`)) return;
  try {
    await api(`/api/cameras/${encodeURIComponent(cam.id)}`, { method: "DELETE" });
  } catch (err) {
    alert(err.message);
  }
  await loadCameras();
}

// ---- start -------------------------------------------------------------

function init() {
  $("add-camera").addEventListener("click", () => openAdd());
  $("add-camera-empty").addEventListener("click", () => openAdd());
  $("add-cancel").addEventListener("click", () => $("add-dialog").close());
  $("rescan").addEventListener("click", scan);
  $("add-form").addEventListener("submit", submitAdd);
  $("add-new").addEventListener("click", () => openSetup($("add-host").value.trim()));
  $("add-to-setup").addEventListener("click", () => openSetup($("add-host").value.trim()));
  $("setup-form").addEventListener("submit", submitSetup);
  $("setup-cancel").addEventListener("click", closeSetup);
  $("setup-to-add").addEventListener("click", () => openAdd($("setup-host").value.trim()));
  $("setup-to-reset").addEventListener("click", () => openSetup($("setup-host").value.trim(), "reset"));
  $("add-reset").addEventListener("click", () => openSetup($("add-host").value.trim(), "reset"));
  $("setup-code").addEventListener("input", onCodeInput);
  $("proof-code").addEventListener("change", showProof);
  $("proof-boot").addEventListener("change", showProof);
  $("details-form").addEventListener("submit", submitDetails);
  $("details-skip").addEventListener("click", closeSetup);
  $("setup-dialog").addEventListener("close", clearSecrets);
  $("forget-camera").addEventListener("click", forget);
  $("connect-open").addEventListener("click", () => {
    const cam = state.cameras.find((c) => c.id === state.selected);
    if (cam) Connect.open(cam);
  });
  $("orientation").addEventListener("change", setOrientation);
  $("grid-toggle").addEventListener("change", (e) => { $("grid-overlay").hidden = !e.target.checked; });
  $("live-pause").addEventListener("click", () => setLivePaused(!state.live.paused));
  $("live-resume").addEventListener("click", () => setLivePaused(false));
  for (const tab of document.querySelectorAll(".tab")) {
    tab.addEventListener("click", () => showPage(tab.dataset.page));
  }
  Timeline.init();
  Masking.init();
  Connect.init();
  Scene.init();
  setInterval(updateAge, 1000);
  setInterval(loadCamerasQuietly, 15000);
  api("/api/app").then((app) => { $("app-version").textContent = `v${app.version}`; }).catch(() => {});
  loadCameras().then(takeHandover);
}

// Refresh online dots without restarting the live view.
async function loadCamerasQuietly() {
  try {
    const data = await api("/api/cameras");
    const same = data.cameras.length === state.cameras.length &&
      data.cameras.every((c, i) => c.id === state.cameras[i].id);
    state.cameras = data.cameras;
    if (!same) return await loadCameras();
    renderCameras();
    // The companion may have found the camera at a new address.
    const cam = state.cameras.find((c) => c.id === state.selected);
    if (cam && cam.fw && state.page === "live") showLiveHost(cam);
  } catch { /* keep the last list */ }
}

init();
