// Cambot companion UI. Plain JS, no build step.
//
// Camera calls go to `${cameraBase(id)}/api/v1/...`. In the companion the
// base is /cam/<id>; if the camera serves this bundle itself (A-14) it is "".
"use strict";

const POLL_MS = 2000;       // live view refresh (mvp-requirements F-11)
const STALE_MS = 8000;      // older than this: show the frame as stale
const HEADERS = { "X-Cambot-Client": "1" };

const $ = (id) => document.getElementById(id);

const state = {
  cameras: [],
  selected: localStorage.getItem("cambot.selected") || "",
  live: { timer: 0, url: "", lastOk: 0, inFlight: false, token: 0 },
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
    throw new Error((data && data.error) || `Request failed (HTTP ${resp.status}).`);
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
  $("live").hidden = !cam;
  stopLive();
  if (!cam) return;
  $("live-name").textContent = cam.name;
  showLiveHost(cam);
  loadOrientation(cam);
  startLive(cam);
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
  $("frame").removeAttribute("src");
  $("frame").hidden = true;
  $("privacy-pill").hidden = true;
  $("updated").textContent = "";
  showFrameState("Connecting…");
  const token = live.token;
  const tick = async () => {
    if (token !== live.token) return;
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

async function fetchFrame(cam, token) {
  const live = state.live;
  try {
    const resp = await fetch(`${cameraBase(cam.id)}/api/v1/frame.jpg`, { headers: HEADERS, cache: "no-store" });
    if (token !== live.token) return;
    if (!resp.ok) {
      let message = `The camera answered HTTP ${resp.status}.`;
      try { message = (await resp.json()).error || message; } catch { /* body not JSON */ }
      if (resp.status === 401) message = "The camera no longer accepts this computer\u2019s token (it may have been revoked). Forget the camera and add it again.";
      throw new Error(message);
    }
    const blob = await resp.blob();
    if (token !== live.token) return;
    const url = URL.createObjectURL(blob);
    $("frame").src = url;
    $("frame").hidden = false;
    if (live.url) URL.revokeObjectURL(live.url);
    live.url = url;
    live.lastOk = Date.now();
    showPrivacy(resp.headers.get("X-Cambot-Privacy"));
    showFrameState("");
    setOnline(cam.id, true);
  } catch (err) {
    if (token !== live.token) return;
    setOnline(cam.id, false);
    showFrameState(live.lastOk ? "Not answering. Showing the last frame." : err.message);
  }
  updateAge();
}

function setOnline(id, online) {
  const cam = state.cameras.find((c) => c.id === id);
  if (cam && cam.online !== online) {
    cam.online = online;
    renderCameras();
  }
}

function showFrameState(message) {
  const el = $("frame-state");
  el.textContent = message;
  el.hidden = !message;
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
  $("add-host").value = host;
  $("add-password").value = "";
  $("add-error").hidden = true;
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
      note("No new cameras found. Enter the address the setup page showed.");
      return;
    }
    list.replaceChildren();
    for (const cam of fresh) {
      const li = document.createElement("li");
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "found-item";
      const name = document.createElement("span");
      name.textContent = cam.name;
      const host = document.createElement("small");
      host.textContent = cam.host;
      btn.append(name, host);
      btn.addEventListener("click", () => {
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
  } finally {
    button.disabled = false;
    button.textContent = "Add camera";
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
  $("forget-camera").addEventListener("click", forget);
  $("orientation").addEventListener("change", setOrientation);
  $("grid-toggle").addEventListener("change", (e) => { $("grid-overlay").hidden = !e.target.checked; });
  setInterval(updateAge, 1000);
  setInterval(loadCamerasQuietly, 15000);
  api("/api/app").then((app) => { $("app-version").textContent = `v${app.version}`; }).catch(() => {});
  loadCameras();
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
    if (cam && cam.fw) showLiveHost(cam);
  } catch { /* keep the last list */ }
}

init();
