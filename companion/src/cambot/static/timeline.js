// Timeline page (requirement A-9): one day of a camera's history, from the
// companion's local copy (A-12). Loaded before app.js; uses its $ and api().
//
// One horizontal strip for the day, zoomed with the mouse wheel, with lanes
// stacked under one time axis: the minutes the camera recorded with each
// minute's peak motion (and the motion at each keyframe), one lane per noul (watch question) plotting its score, and
// the keyframes that got a caption. Hover to scrub (captions and scores come
// from the local copy, nothing is asked of the camera), click to load the
// recorded picture, drag to choose a range to play or download.
//
// Companion routes, not camera routes: the history lives in the companion.
// (When the camera serves this bundle itself, A-14, this page needs the
// camera's own history API first.)
"use strict";

const Timeline = (() => {
  const REFRESH_MS = 30000;
  const STEP_S = 10;
  const SLOW = "With face masking on, video loads slowly: one minute can take several minutes. You can turn it off on the Live page.";
  const MAX_CLIP_S = 600;
  const YES = 0.5;
  const NOUL_GAP_S = 300;  // longer than this without a score breaks the line
  const dayMs = 86400000;
  // The bar height of a motion level is logarithmic: the level is the mean
  // change over the whole picture, so a pipette scores a few thousandths and a
  // person in front of the camera a hundred times that. One thousandth, the
  // smallest the camera stores, is the thin line at the bottom.
  const MOTION_LOW = 0.001;
  const MOTION_TOP = 0.01;  // a full bar stands for at least this much

  const tl = {
    cam: null,
    day: null,           // local midnight (Date) of the day shown
    data: null,
    view: null,          // {from, to} Unix seconds shown on the strip
    lanes: [],           // [{kind, label, y, h, color}]
    lanesH: 0,
    laneKey: "",
    canvas: null,
    hoverCaption: null,
    timer: 0,
    token: 0,
    sel: null,           // {from, to} Unix seconds
    save: null,          // the download: {clip, cam}; its clip may no longer be the one on show
    at: null,            // previewed time, Unix seconds
    hover: null,
    drag: null,
    // The picture panel. turn goes up whenever something else should be shown;
    // an answer to an older turn is dropped. want: the time still to be asked
    // for. busy: cameras with a request open.
    frame: { url: "", turn: 0, want: null, busy: new Set(), taken: null, swapping: false },
    clip: null,          // the ClipPlayer of the selection, once Play was pressed
    shown: null,         // the clip picture on the page
  };

  // ---- time helpers ------------------------------------------------------
  const midnight = (d) => new Date(d.getFullYear(), d.getMonth(), d.getDate());
  const addDays = (d, n) => new Date(d.getFullYear(), d.getMonth(), d.getDate() + n);
  const secs = (d) => d.getTime() / 1000;
  const pad = (n) => String(n).padStart(2, "0");
  const dateValue = (d) => `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
  const clock = (t, withSecs = true) => {
    const d = new Date(t * 1000);
    return withSecs ? `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`
      : `${pad(d.getHours())}:${pad(d.getMinutes())}`;
  };
  const dayLabel = (d) => d.toLocaleDateString(undefined, { weekday: "short", day: "numeric", month: "short", year: "numeric" });
  const ago = (t) => {
    const s = Math.max(0, Math.round(Date.now() / 1000 - t));
    if (s < 60) return "just now";
    if (s < 3600) return `${Math.round(s / 60)} min ago`;
    if (s < 86400) return `${Math.round(s / 3600)} h ago`;
    return `${Math.round(s / 86400)} days ago`;
  };
  // 0.004 is "0.4%": rounding to whole percents would call it no motion.
  const percent = (m) => `${(m * 100).toFixed(m < 0.1 ? 1 : 0)}%`;
  const span = (a, b) => {
    const s = Math.round(b - a);
    if (s < 60) return `${s} s`;
    const m = Math.floor(s / 60);
    if (m >= 60) return m % 60 ? `${Math.floor(m / 60)} h ${m % 60} min` : `${m / 60} h`;
    return s % 60 ? `${m} min ${s % 60} s` : `${m} min`;
  };

  function colors() {
    const css = getComputedStyle(document.documentElement);
    const v = (name) => css.getPropertyValue(name).trim();
    return { bg: v("--surface-2"), rec: v("--accent"), text: v("--text"), muted: v("--muted"),
      warn: v("--warn"), ok: v("--ok"), border: v("--border") };
  }

  // ---- lifecycle ---------------------------------------------------------
  function init() {
    $("tl-prev").addEventListener("click", () => setDay(addDays(tl.day, -1)));
    $("tl-next").addEventListener("click", () => setDay(addDays(tl.day, 1)));
    $("tl-today").addEventListener("click", () => setDay(midnight(new Date())));
    $("tl-date").addEventListener("change", (e) => {
      const [y, m, d] = e.target.value.split("-").map(Number);
      if (y && m && d) setDay(new Date(y, m - 1, d));
    });
    $("tl-play").addEventListener("click", play);
    $("tl-download").addEventListener("click", download);
    $("save-cancel").addEventListener("click", endSave);
    $("save-retry").addEventListener("click", fetchSave);
    window.addEventListener("beforeunload", (e) => { if (tl.save && tl.save.clip.loading) e.preventDefault(); });
    $("tl-clear").addEventListener("click", () => { stopClip(); tl.sel = null; tl.at = null; clearPicture(); renderDetail(); draw(); });
    $("tl-back").addEventListener("click", () => step(-STEP_S));
    $("tl-fwd").addEventListener("click", () => step(STEP_S));
    $("tl-jump").addEventListener("click", () => {
      const last = tl.data && tl.data.history.last;
      if (last) setDay(midnight(new Date((last - 1) * 1000)));
    });
    const board = $("tl-day");
    board.addEventListener("pointermove", onMove);
    board.addEventListener("pointerleave", () => { tl.hover = null; tl.hoverCaption = null; $("tl-tip").hidden = true; draw(); });
    board.addEventListener("wheel", onWheel, { passive: false });
    $("tl-whole").addEventListener("click", () => { resetView(); draw(); });
    board.addEventListener("pointerdown", onDown);
    board.addEventListener("pointerup", onUp);
    board.addEventListener("keydown", onKey);
    window.addEventListener("resize", () => { if (tl.cam) draw(); });
    try {
      $("tl-zone").textContent = `Times in ${Intl.DateTimeFormat().resolvedOptions().timeZone}`;
    } catch { /* no zone name */ }
  }

  function show(cam) {
    const changed = !tl.cam || tl.cam.id !== cam.id;
    if (changed) { stopClip(); clearPicture(); }
    tl.cam = cam;
    $("tl-name").textContent = cam.name;
    if (changed || !tl.day) {
      tl.day = midnight(new Date());
      tl.sel = null;
      tl.at = null;
      tl.data = null;
      resetView();
    }
    // Ask for a sync pass now rather than in up to a minute.
    api(`/api/cameras/${encodeURIComponent(cam.id)}/sync`, { method: "POST" }).catch(() => {});
    layout();
    load();
  }

  function stop() {
    tl.token += 1;
    clearTimeout(tl.timer);
    stopClip();
  }

  function setDay(day) {
    const today = midnight(new Date());
    if (day > today) day = today;
    tl.day = day;
    tl.data = null;
    stopClip();
    clearPicture();
    tl.sel = null;
    tl.at = null;
    resetView();
    layout();
    load();
  }

  async function load() {
    const token = ++tl.token;
    clearTimeout(tl.timer);
    const cam = tl.cam;
    const from = secs(tl.day);
    const to = secs(addDays(tl.day, 1));
    try {
      const data = await api(`/api/cameras/${encodeURIComponent(cam.id)}/timeline?from=${from}&to=${to}`,
        { cache: "no-store" });
      if (token !== tl.token) return;
      tl.data = data;
    } catch (err) {
      if (token !== tl.token) return;
      $("tl-sync").textContent = `Could not read the history: ${err.message}`;
    }
    render();
    // Keep today current; past days change only while something is being copied.
    const sync = tl.data && tl.data.sync;
    if (to > Date.now() / 1000 || (sync && (!sync.caught_up || sync.running)) || motionGaps().pending) {
      tl.timer = setTimeout(() => { if (token === tl.token) load(); }, REFRESH_MS);
    }
  }

  // ---- render ------------------------------------------------------------
  function render() {
    $("tl-date").value = dateValue(tl.day);
    $("tl-date").max = dateValue(new Date());
    $("tl-next").disabled = tl.day >= midnight(new Date());
    renderSync();
    renderNotices();
    renderEmpty();
    renderMask();
    const gaps = motionGaps();
    $("tl-unknown").hidden = !(gaps.pending || gaps.gone);
    layout();
    renderDetail();
  }

  function renderSync() {
    const d = tl.data;
    if (!d) { $("tl-sync").textContent = "Loading history…"; return; }
    const s = d.sync;
    const h = d.history;
    const parts = [dayLabel(tl.day)];
    if (s.running) parts.push("syncing now");
    else if (s.last_ok) parts.push(`history synced ${ago(s.last_ok)}`);
    else if (!s.last_try) parts.push("history not synced yet");
    if (h.records || h.minutes) parts.push(`${h.minutes.toLocaleString()} recorded minutes, ${h.records.toLocaleString()} keyframes kept on this computer`);
    $("tl-sync").textContent = parts.join(" · ");
  }

  // Clips are masked, or not, by the camera's setting at the time they are sent.
  function renderMask() {
    const mask = tl.data ? tl.data.sync.face_mask : null;
    $("tl-mask").textContent = mask === true ? `The camera masks faces in clips and pictures. ${SLOW}`
      : mask === false ? "Face masking is off on this camera: faces in clips and pictures are not hidden."
        : "It is not known whether this camera masks faces.";
  }

  function notice(kind, text) {
    const li = document.createElement("li");
    li.className = `notice ${kind}`;
    li.textContent = text;
    return li;
  }

  function renderNotices() {
    const list = $("tl-notices");
    list.replaceChildren();
    const d = tl.data;
    if (!d) return;
    const s = d.sync;
    if (s.online === false) {
      list.append(notice("warn", "The camera is not answering. This is the history saved on this computer; it fills in again when the camera is back."));
    } else if (s.error) {
      list.append(notice("warn", s.error));
    }
    if (s.time_synced === false) {
      list.append(notice("warn", "The camera’s clock is not set, so what it records now has no time and cannot be shown here. "
        + "The camera sets its clock from the internet (NTP); on a network that blocks NTP it stays unset until "
        + "the clock is set from this computer (the Health page, coming next)."));
    }
    if (s.indexing === false && s.watch === false) {
      list.append(notice("info", "Indexing is off on this camera, so there are no new captions or noul scores: "
        + "the camera writes keyframes only while indexing or watch questions are on. Recorded minutes and their motion do not need it."));
    }
    const gaps = motionGaps();
    const count = (n) => (n === 1 ? "1 recorded minute has" : `${n.toLocaleString()} recorded minutes have`);
    if (gaps.pending && s.motion_api === false) {
      list.append(notice("warn", `${count(gaps.pending)} no motion level here (hatched). That does not mean nothing moved: `
        + "this camera’s firmware does not report motion. The levels are on its SD card and fill in after a firmware update, "
        + "for video still on the card."));
    } else if (gaps.pending) {
      list.append(notice("info", `${count(gaps.pending)} no motion level yet (hatched). That does not mean nothing moved: `
        + "the levels are read from the camera’s SD card, an hour of video at a time."));
    }
    if (gaps.gone) {
      list.append(notice("info", `${count(gaps.gone)} no motion level (hatched) and the camera’s SD card no longer has the video, `
        + "so it is not known whether anything moved."));
    }
    if (d.thinned) {
      list.append(notice("info", "This day has more keyframes than the page draws at once; some keyframes without a caption are left out."));
    }
  }

  // Recorded minutes of the day without any motion level, from the minute or
  // a keyframe in it: still to be read from the card, or gone from it.
  function motionGaps() {
    const gaps = { pending: 0, gone: 0 };
    if (!tl.data) return gaps;
    const known = keyframeMinutes();
    for (const m of tl.data.minutes) {
      if (typeof m.motion === "number" || known.has(m.t)) continue;
      if (m.motion_checked) gaps.gone += 1; else gaps.pending += 1;
    }
    return gaps;
  }

  function keyframeMinutes() {
    const known = new Set();
    for (const r of tl.data ? tl.data.records : []) {
      if (typeof r.motion === "number") known.add(Math.floor(r.t / 60) * 60);
    }
    return known;
  }

  function dayHasData() {
    const d = tl.data;
    return Boolean(d && (d.minutes.length || d.records.length));
  }

  function renderEmpty() {
    const d = tl.data;
    const empty = $("tl-empty");
    const jump = $("tl-jump");
    jump.hidden = true;
    $("tl-board").hidden = Boolean(d && !d.history.minutes && !d.history.records);
    if (!d || dayHasData()) { empty.hidden = true; return; }
    const h = d.history;
    let text;
    if (!h.minutes && !h.records) {
      if (!d.sync.last_try) {
        text = "No history on this computer yet. The first copy from the camera starts within a few seconds.";
      } else {
        text = "No recordings yet. The camera lists the minutes it recorded once its clock is set and an SD card is in. "
          + "It keeps the last 12 hours in memory; this computer keeps them after that.";
        if (d.sync.hours_kept) {
          text += ` The card holds about ${d.sync.hours_kept} hours of older video, which the camera cannot list yet.`;
        }
      }
    } else {
      text = `Nothing recorded on ${dayLabel(tl.day)}.`;
      if (h.last && (h.last <= secs(tl.day) || h.last > secs(addDays(tl.day, 1)))) {
        jump.textContent = `Go to the latest recording (${dayLabel(new Date((h.last - 1) * 1000))})`;
        jump.hidden = false;
      }
    }
    $("tl-empty-text").textContent = text;
    empty.hidden = false;
  }

  // ---- the strip ---------------------------------------------------------
  // One horizontal timeline for the day, zoomed with the mouse wheel. Lanes
  // stacked under it share its time axis: recorded minutes with motion bars,
  // one lane per noul plotting its score, and a lane of caption bars.
  const LANE_GAP = 6;
  const AXIS_H = 20;
  const MIN_VIEW_S = 120;
  const NOUL_COLORS = ["#d97706", "#7c3aed", "#0891b2", "#db2777", "#65a30d", "#dc2626"];

  function dayBounds() {
    return { from: secs(tl.day), to: secs(addDays(tl.day, 1)) };
  }

  function resetView() {
    tl.view = dayBounds();
  }

  function clampView(from, to) {
    const day = dayBounds();
    let width = Math.max(MIN_VIEW_S, Math.min(day.to - day.from, to - from));
    if (from < day.from) from = day.from;
    if (from + width > day.to) from = day.to - width;
    tl.view = { from, to: from + width };
  }

  function noulLabels() {
    const seen = new Set();
    for (const r of tl.data ? tl.data.records : []) for (const k of Object.keys(r.nouls || {})) seen.add(k);
    return [...seen].sort();
  }

  // Rebuild the lane labels when the set of lanes changes; the canvas stays.
  function layout() {
    const lanes = [{ kind: "rec", label: "Recorded · motion", h: 56 }];
    noulLabels().forEach((label, i) => lanes.push({ kind: "noul", label, h: 40, color: NOUL_COLORS[i % NOUL_COLORS.length] }));
    lanes.push({ kind: "cap", label: "Captions", h: 26 });
    let y = 0;
    for (const lane of lanes) { lane.y = y; y += lane.h + LANE_GAP; }
    tl.lanes = lanes;
    tl.lanesH = y - LANE_GAP;
    const key = lanes.map((l) => l.kind + l.label).join("|");
    const board = $("tl-day");
    if (key !== tl.laneKey || !tl.canvas) {
      tl.laneKey = key;
      const labels = document.createElement("div");
      labels.className = "tl-labels";
      for (const lane of lanes) {
        const el = document.createElement("div");
        el.className = `tl-label ${lane.kind}`;
        el.style.height = `${lane.h}px`;
        el.style.marginBottom = `${LANE_GAP}px`;
        el.title = lane.label;
        const key = document.createElement("i");
        key.className = `key ${lane.kind}`;
        if (lane.color) key.style.background = lane.color;
        const text = document.createElement("span");
        text.textContent = lane.label;
        el.append(key, text);
        labels.append(el);
      }
      const canvas = tl.canvas || document.createElement("canvas");
      canvas.className = "tl-strip";
      tl.canvas = canvas;
      board.replaceChildren(labels, canvas);
    }
    tl.canvas.style.height = `${tl.lanesH + AXIS_H}px`;
    draw();
  }

  function tickStep(viewS, width) {
    const steps = [60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600];
    for (const s of steps) if ((s / viewS) * width >= 64) return s;
    return 21600;
  }

  function draw() {
    const cv = tl.canvas;
    if (!cv || !tl.view) return;
    renderView();
    const c = colors();
    const d = tl.data;
    const ratio = window.devicePixelRatio || 1;
    const w = cv.clientWidth;
    const h = cv.clientHeight;
    if (!w || !h) return;
    if (cv.width !== Math.round(w * ratio) || cv.height !== Math.round(h * ratio)) {
      cv.width = Math.round(w * ratio);
      cv.height = Math.round(h * ratio);
    }
    const g = cv.getContext("2d");
    g.setTransform(ratio, 0, 0, ratio, 0, 0);
    g.clearRect(0, 0, w, h);
    const v = tl.view;
    const pps = w / (v.to - v.from);  // pixels per second
    const x = (t) => (t - v.from) * pps;
    const now = Date.now() / 1000;
    const nowX = Math.min(w, Math.max(0, x(now)));
    const records = d ? d.records : [];
    const lo = lowerBound(records, v.from - 300);

    // lane backgrounds: filled up to now, an outline for what is still to come
    for (const lane of tl.lanes) {
      g.fillStyle = c.bg;
      g.fillRect(0, lane.y, nowX, lane.h);
      if (nowX < w) {
        g.strokeStyle = c.border;
        g.strokeRect(nowX + 0.5, lane.y + 0.5, w - nowX - 1, lane.h - 1);
      }
    }

    // gridlines and the axis
    const stepS = tickStep(v.to - v.from, w);
    const offset = -new Date(v.from * 1000).getTimezoneOffset() * 60;  // ticks on local hours
    g.font = "11px system-ui, sans-serif";
    g.textBaseline = "top";
    for (let t = Math.ceil((v.from + offset) / stepS) * stepS - offset; t <= v.to; t += stepS) {
      const px = Math.round(x(t)) + 0.5;
      g.fillStyle = c.border;
      g.fillRect(px - 0.5, 0, 1, tl.lanesH);
      g.fillStyle = c.muted;
      const label = clock(t, false);
      const tw = g.measureText(label).width;
      g.fillText(label, Math.min(w - tw, Math.max(0, px - tw / 2)), tl.lanesH + 5);
    }

    for (const lane of tl.lanes) {
      g.save();
      g.beginPath();
      g.rect(0, lane.y, w, lane.h);
      g.clip();
      if (lane.kind === "rec") drawRecorded(g, lane, x, c, records, lo, pps);
      else if (lane.kind === "noul") drawNoul(g, lane, x, records, lo, w);
      else drawCaptions(g, lane, x, c, records, lo, w);
      g.restore();
    }

    // selection, previewed time and hover, across every lane
    const sel = tl.drag ? norm(tl.drag.from, tl.drag.to) : tl.sel;
    if (sel && sel.to > v.from && sel.from < v.to) {
      const a = x(Math.max(sel.from, v.from));
      const b = x(Math.min(sel.to, v.to));
      g.fillStyle = c.text;
      g.globalAlpha = 0.12;
      g.fillRect(a, 0, Math.max(2, b - a), tl.lanesH);
      g.globalAlpha = 1;
    }
    for (const [t, color, width] of [[tl.at, c.text, 2], [tl.hover, c.muted, 1]]) {
      if (t !== null && t >= v.from && t <= v.to) {
        g.fillStyle = color;
        g.fillRect(x(t) - width / 2, 0, width, tl.lanesH);
      }
    }
  }

  function drawRecorded(g, lane, x, c, records, lo, pps) {
    const v = tl.view;
    const mins = tl.data ? tl.data.minutes : [];
    g.fillStyle = c.rec;
    g.globalAlpha = 0.28;
    // merge back-to-back minutes into runs so there are no seams
    let runStart = null;
    let runEnd = null;
    const flush = () => {
      if (runStart !== null && runEnd > v.from && runStart < v.to) {
        g.fillRect(x(runStart), lane.y, Math.max(1, x(runEnd) - x(runStart)), lane.h);
      }
    };
    for (const m of mins) {
      if (runEnd === m.t) { runEnd = m.t + 60; continue; }
      flush();
      runStart = m.t;
      runEnd = m.t + 60;
    }
    flush();
    g.globalAlpha = 1;
    let peak = MOTION_TOP;
    for (const list of [mins, records]) {
      for (const r of list) if (typeof r.motion === "number" && r.motion > peak) peak = r.motion;
    }
    const barH = (m) => {
      const level = m > MOTION_LOW ? Math.log(m / MOTION_LOW) / Math.log(peak / MOTION_LOW) : 0;
      return Math.max(1.5, level * (lane.h - 4));
    };
    const bar = (left, width, m) => {
      const bh = barH(m);
      g.fillRect(left, lane.y + lane.h - bh, width, bh);
    };

    // Each minute's peak. Zoomed out, minutes share a pixel: the highest counts.
    const known = keyframeMinutes();
    const columns = new Map();
    const unknown = [];  // runs of minutes whose motion is not known
    g.fillStyle = c.rec;
    g.globalAlpha = 0.6;
    for (const m of mins) {
      if (m.t + 60 <= v.from || m.t >= v.to) continue;
      if (typeof m.motion === "number") {
        if (pps * 60 >= 2) { bar(x(m.t), pps * 60 - (pps * 60 >= 6 ? 1 : 0), m.motion); continue; }
        const px = Math.floor(x(m.t));
        columns.set(px, Math.max(columns.get(px) || 0, m.motion));
      } else if (!known.has(m.t)) {
        const last = unknown[unknown.length - 1];
        if (last && last[1] === m.t) last[1] = m.t + 60; else unknown.push([m.t, m.t + 60]);
      }
    }
    for (const [px, m] of columns) bar(px, Math.max(1, Math.ceil(pps * 60)), m);
    g.globalAlpha = 1;
    drawUnknown(g, lane, x, c, unknown);

    const bw = Math.max(1.5, Math.min(4, pps * 8));
    g.fillStyle = c.rec;
    for (let i = lo; i < records.length && records[i].t <= v.to + 60; i++) {
      const r = records[i];
      if (typeof r.motion !== "number") continue;
      bar(x(r.t) - bw / 2, bw, r.motion);
    }
  }

  // Hatching over minutes whose motion is not known, so they do not look like
  // minutes in which nothing moved.
  function drawUnknown(g, lane, x, c, runs) {
    const v = tl.view;
    g.strokeStyle = c.muted;
    g.lineWidth = 1;
    for (const [from, to] of runs) {
      const a = x(Math.max(from, v.from));
      const b = Math.max(a + 2, x(Math.min(to, v.to)));
      g.save();
      g.beginPath();
      g.rect(a, lane.y, b - a, lane.h);
      g.clip();
      g.beginPath();
      for (let px = Math.floor(a / 6) * 6; px < b + lane.h; px += 6) {
        g.moveTo(px, lane.y);
        g.lineTo(px - lane.h, lane.y + lane.h);
      }
      g.stroke();
      g.restore();
    }
  }

  // The score as a line, 0 at the bottom and 1 at the top, broken where
  // there was no score for a while; dots once points are far enough apart.
  function drawNoul(g, lane, x, records, lo, w) {
    const v = tl.view;
    const top = lane.y + 3;
    const span = lane.h - 6;
    const y = (s) => top + (1 - s) * span;
    g.strokeStyle = lane.color;
    g.globalAlpha = 0.35;
    g.setLineDash([3, 3]);
    g.beginPath();
    g.moveTo(0, Math.round(y(YES)) + 0.5);
    g.lineTo(w, Math.round(y(YES)) + 0.5);
    g.stroke();
    g.setLineDash([]);
    g.globalAlpha = 1;
    const pts = [];
    for (let i = lo; i < records.length && records[i].t <= v.to + 300; i++) {
      const s = (records[i].nouls || {})[lane.label];
      if (typeof s === "number") pts.push([records[i].t, s]);
    }
    if (!pts.length) return;
    const runs = [[pts[0]]];
    for (let i = 1; i < pts.length; i++) {
      if (pts[i][0] - pts[i - 1][0] > NOUL_GAP_S) runs.push([]);
      runs[runs.length - 1].push(pts[i]);
    }
    g.lineWidth = 1.5;
    g.lineJoin = "round";
    for (const run of runs) {
      g.beginPath();
      run.forEach(([t, s], i) => (i ? g.lineTo(x(t), y(s)) : g.moveTo(x(t), y(s))));
      if (run.length === 1) g.lineTo(x(run[0][0]) + 1.5, y(run[0][1]));
      g.strokeStyle = lane.color;
      g.stroke();
      // soft fill under the line
      g.lineTo(x(run[run.length - 1][0]), y(0));
      g.lineTo(x(run[0][0]), y(0));
      g.closePath();
      g.fillStyle = lane.color;
      g.globalAlpha = 0.12;
      g.fill();
      g.globalAlpha = 1;
    }
    let minGap = Infinity;
    for (let i = 1; i < pts.length; i++) minGap = Math.min(minGap, x(pts[i][0]) - x(pts[i - 1][0]));
    if (minGap >= 8) {
      g.fillStyle = lane.color;
      for (const [t, s] of pts) { g.beginPath(); g.arc(x(t), y(s), 2.5, 0, Math.PI * 2); g.fill(); }
    }
    g.lineWidth = 1;
  }

  function drawCaptions(g, lane, x, c, records, lo) {
    const v = tl.view;
    const hot = tl.hoverCaption;
    for (let i = lo; i < records.length && records[i].t <= v.to + 60; i++) {
      const r = records[i];
      if (!r.caption) continue;
      const isHot = hot && hot.t === r.t;
      g.fillStyle = isHot ? c.text : c.muted;
      const bw = isHot ? 3 : 2;
      g.fillRect(x(r.t) - bw / 2, lane.y + 3, bw, lane.h - 6);
    }
  }

  function renderView() {
    const v = tl.view;
    const day = dayBounds();
    const whole = v.from <= day.from && v.to >= day.to;
    $("tl-view").textContent = whole ? "Whole day (scroll to zoom in)"
      : `${clock(v.from, v.to - v.from < 1800)} – ${clock(v.to, v.to - v.from < 1800)} (${span(v.from, v.to)})`;
    $("tl-whole").disabled = whole;
  }

  function lowerBound(recs, t) {
    let lo = 0;
    let hi = recs.length;
    while (lo < hi) { const mid = (lo + hi) >> 1; if (recs[mid].t < t) lo = mid + 1; else hi = mid; }
    return lo;
  }

  function norm(a, b) {
    return a <= b ? { from: a, to: b } : { from: b, to: a };
  }

  // Time and lane under the pointer; time is null off the strip.
  function pointAt(event) {
    const cv = tl.canvas;
    if (!cv) return { t: null, lane: null };
    const r = cv.getBoundingClientRect();
    if (event.clientY < r.top - 2 || event.clientY > r.bottom + 2) return { t: null, lane: null };
    const f = Math.min(1, Math.max(0, (event.clientX - r.left) / r.width));
    const v = tl.view;
    const t = Math.min(Math.round(v.from + f * (v.to - v.from)), Math.floor(Date.now() / 1000));
    const y = event.clientY - r.top;
    const lane = tl.lanes.find((l) => y >= l.y - LANE_GAP / 2 && y < l.y + l.h + LANE_GAP / 2) || null;
    return { t, lane, f };
  }

  function timeAt(event) {
    return pointAt(event).t;
  }

  function nearest(t, within, test = () => true) {
    const recs = tl.data ? tl.data.records : [];
    const i0 = lowerBound(recs, t);
    let best = null;
    for (let i = i0 - 1; i >= 0 && t - recs[i].t <= within; i--) if (test(recs[i])) { best = recs[i]; break; }
    for (let i = i0; i < recs.length && recs[i].t - t <= within; i++) {
      if (test(recs[i])) { if (!best || recs[i].t - t < t - best.t) best = recs[i]; break; }
    }
    return best;
  }

  function recordedAt(t) {
    const m = Math.floor(t / 60) * 60;
    return (tl.data && tl.data.minutes.find((x) => x.t === m)) || null;
  }

  function onMove(event) {
    const { t, lane } = pointAt(event);
    tl.hover = t;
    tl.hoverCaption = null;
    if (tl.drag && t !== null) {
      tl.drag.to = t;
      if (Math.abs(tl.drag.to - tl.drag.from) >= 5) tl.drag.moved = true;
    }
    const tip = $("tl-tip");
    if (t === null) { tip.hidden = true; draw(); return; }
    const perPx = (tl.view.to - tl.view.from) / tl.canvas.clientWidth;
    let text = clock(t);
    if (tl.drag && tl.drag.moved) {
      const s = norm(tl.drag.from, tl.drag.to);
      text = `${clock(s.from)} – ${clock(s.to)} (${span(s.from, s.to)})`;
    } else if (lane && lane.kind === "cap") {
      const rec = nearest(t, Math.max(30, perPx * 8), (r) => Boolean(r.caption));
      tl.hoverCaption = rec;
      text = rec ? `${clock(rec.t)} · ${rec.caption}` : `${text} · no caption here`;
    } else if (lane && lane.kind === "noul") {
      const rec = nearest(t, Math.max(NOUL_GAP_S, perPx * 8), (r) => typeof (r.nouls || {})[lane.label] === "number");
      text = rec ? `${clock(rec.t)} · ${lane.label} ${rec.nouls[lane.label].toFixed(2)}` : `${text} · no score`;
    } else {
      const rec = nearest(t, Math.max(30, perPx * 4), (r) => typeof r.motion === "number");
      const minute = recordedAt(t);
      if (!minute) text += " · nothing recorded";
      else if (typeof minute.motion === "number") text += ` · peak motion this minute ${percent(minute.motion)}`;
      else if (rec) text += ` · motion ${percent(rec.motion)}`;
      else text += " · recorded, motion not known";
    }
    tip.textContent = text;
    const box = $("tl-board").getBoundingClientRect();
    tip.style.left = `${Math.min(event.clientX - box.left + 12, box.width - 370)}px`;
    tip.style.top = `${event.clientY - box.top + 16}px`;
    tip.hidden = false;
    draw();
  }

  // Wheel up zooms in around the pointer, wheel down zooms out; a sideways
  // wheel (or Shift+wheel) pans.
  function onWheel(event) {
    if (!tl.canvas || !tl.view) return;
    event.preventDefault();
    const scale = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? 400 : 1;
    let dx = event.deltaX * scale;
    let dy = event.deltaY * scale;
    if (event.shiftKey && !dx) { dx = dy; dy = 0; }
    const r = tl.canvas.getBoundingClientRect();
    const v = tl.view;
    const width = v.to - v.from;
    if (Math.abs(dx) > Math.abs(dy)) {
      const shift = (dx / r.width) * width;
      clampView(v.from + shift, v.to + shift);
    } else {
      const f = Math.min(1, Math.max(0, (event.clientX - r.left) / r.width));
      const anchor = v.from + f * width;
      const next = width * Math.exp(dy * 0.002);
      const day = dayBounds();
      const w2 = Math.max(MIN_VIEW_S, Math.min(day.to - day.from, next));
      clampView(anchor - f * w2, anchor - f * w2 + w2);
    }
    onMove(event);
  }

  function zoomBy(factor) {
    const v = tl.view;
    const mid = tl.at !== null && tl.at >= v.from && tl.at <= v.to ? tl.at : (v.from + v.to) / 2;
    const f = (mid - v.from) / (v.to - v.from);
    const w2 = (v.to - v.from) * factor;
    clampView(mid - f * w2, mid - f * w2 + w2);
    draw();
  }

  // Keep a time in view, panning without changing the zoom.
  function reveal(t) {
    const v = tl.view;
    if (t >= v.from && t <= v.to) return;
    const width = v.to - v.from;
    clampView(t - width / 2, t + width / 2);
  }

  function onDown(event) {
    const t = timeAt(event);
    if (t === null || event.button !== 0) return;
    $("tl-day").setPointerCapture(event.pointerId);
    tl.drag = { from: t, to: t, moved: false };
  }

  function onUp(event) {
    const drag = tl.drag;
    tl.drag = null;
    if (!drag) return;
    const t = timeAt(event) ?? drag.to;
    stopClip();
    if (drag.moved) {
      let s = norm(drag.from, t);
      if (s.to - s.from > MAX_CLIP_S) s = { from: s.from, to: s.from + MAX_CLIP_S };
      tl.sel = s;
      preview(s.from);
    } else {
      // A click: look at that moment; the minute around it is the selection.
      const m = Math.floor(t / 60) * 60;
      tl.sel = { from: m, to: Math.min(m + 60, Math.floor(Date.now() / 1000)) };
      preview(t);
    }
    renderDetail(true);
    draw();
  }

  function onKey(event) {
    if (event.key === "+" || event.key === "=") { event.preventDefault(); zoomBy(0.5); return; }
    if (event.key === "-") { event.preventDefault(); zoomBy(2); return; }
    if (event.key === "0") { event.preventDefault(); resetView(); draw(); return; }
    if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
    event.preventDefault();
    step(event.key === "ArrowLeft" ? -STEP_S : STEP_S);
  }

  function step(delta) {
    const base = tl.at ?? (tl.sel ? tl.sel.from : null);
    if (base === null) return;
    const t = Math.max(secs(tl.day), Math.min(secs(addDays(tl.day, 1)) - 1, base + delta));
    stopClip();
    preview(t);
    reveal(t);
    renderDetail();
    draw();
  }

  // ---- detail: picture, selection, keyframes -----------------------------
  function renderDetail(reveal = false) {
    const detail = $("tl-detail");
    if (!tl.sel && tl.at === null) { detail.hidden = true; return; }
    const wasHidden = detail.hidden;
    detail.hidden = false;
    if (reveal && wasHidden) detail.scrollIntoView({ behavior: "smooth", block: "nearest" });
    $("tl-at").textContent = tl.at !== null ? clock(tl.at) : "";
    showTaken();
    const sel = tl.sel;
    $("tl-range").textContent = sel ? `${clock(sel.from)} – ${clock(sel.to)} (${span(sel.from, sel.to)})` : "Nothing selected.";
    $("tl-play").disabled = !sel;
    renderClip();
    const list = $("tl-records");
    list.replaceChildren();
    const recs = (tl.data ? tl.data.records : []).filter((r) => sel && r.t >= sel.from && r.t <= sel.to);
    if (!recs.length) {
      const li = document.createElement("li");
      li.className = "muted";
      li.textContent = tl.data && (tl.data.sync.indexing || tl.data.sync.watch)
        ? "No keyframes in this range." : "No keyframes in this range (indexing is off).";
      list.append(li);
      return;
    }
    for (const r of recs.slice(0, 200)) {
      const li = document.createElement("li");
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "tl-record";
      const time = document.createElement("span");
      time.className = "tl-record-time";
      time.textContent = clock(r.t);
      const body = document.createElement("span");
      body.className = "tl-record-body";
      const cap = document.createElement("span");
      cap.textContent = r.caption || (typeof r.motion === "number" ? `Motion ${percent(r.motion)}` : "Keyframe");
      body.append(cap);
      const nouls = Object.entries(r.nouls || {});
      if (nouls.length) {
        const chips = document.createElement("span");
        chips.className = "chips";
        for (const [label, score] of nouls) {
          const chip = document.createElement("span");
          chip.className = "chip" + (score >= YES ? " yes" : "");
          chip.textContent = `${label} ${score.toFixed(2)}`;
          chips.append(chip);
        }
        body.append(chips);
      }
      btn.append(time, body);
      btn.addEventListener("click", () => { stopClip(); preview(r.t); reveal(r.t); renderDetail(); draw(); });
      li.append(btn);
      list.append(li);
    }
  }

  // What changes while a clip loads and plays: the button, the bar under the
  // picture, the time on it and the message over it.
  function renderClip() {
    const { clip } = tl;
    $("tl-play").textContent = clip && clip.playing ? "Pause" : "Play";
    $("tl-download").disabled = !tl.sel || Boolean(tl.save && tl.save.clip.loading);
    $("tl-progress").hidden = !clip;
    $("tl-stamp").hidden = !(clip && clip.picture);
    if (!clip) return;
    const part = (t) => `${Math.min(100, (100 * (t - clip.from)) / (clip.to - clip.from)).toFixed(1)}%`;
    $("tl-loaded").style.width = part(clip.loaded);
    $("tl-played").style.width = part(clip.at);
    $("tl-progress").setAttribute("aria-valuetext", `${clock(clip.at)}, loaded to ${clock(clip.loaded)}`);
    if (clip.picture) $("tl-stamp").textContent = clock(clip.picture.t);
    if (clip.error && !clip.playing) frameState(clip.error);
    else if (clip.playing && clip.waiting) {
      const slow = tl.data && tl.data.sync.face_mask === true ? ` ${SLOW}` : "";
      frameState((clip.at > clip.from ? "Loading more video…" : "Loading the video…") + slow, true);
    } else frameState("");
  }

  function onClip(clip) {
    if (tl.save && tl.save.clip === clip) saveWhenLoaded();
    if (clip !== tl.clip) return;
    renderClip();
    if (!clip.playing && !clip.picture) return;  // only downloading: the chosen time stays
    tl.at = clip.at;
    $("tl-at").textContent = clock(tl.at);
    showClipPicture();
    draw();
  }

  // One picture at a time; the latest one when the last is on the page.
  async function showClipPicture() {
    const f = tl.frame;
    const { clip } = tl;
    if (f.swapping || !clip || !clip.picture || clip.picture === tl.shown) return;
    const { turn } = f;
    tl.shown = clip.picture;
    f.swapping = true;
    const old = f.url;
    f.url = URL.createObjectURL(clip.picture.blob);
    try {
      await Picture.swap($("tl-frame"), f.url);
    } catch { /* a bad picture: the one before stays */ }
    f.swapping = false;
    if (old) URL.revokeObjectURL(old);
    if (turn === f.turn) showClipPicture();
  }

  function frameState(text, loading = false) {
    $("tl-frame-text").textContent = text;
    $("tl-frame-spinner").hidden = !loading;
    $("tl-frame-state").hidden = !text;
  }

  // Empty the panel; whatever is still on its way is dropped.
  function clearPicture() {
    const f = tl.frame;
    f.turn += 1;
    f.want = null;
    f.taken = null;
    Picture.clear($("tl-frame"));
    if (f.url) URL.revokeObjectURL(f.url);
    f.url = "";
    $("tl-privacy").hidden = true;
    showTaken();
    frameState("");
    return f.turn;
  }

  // The nearest frame can be up to a minute off; say so when it shows.
  function showTaken() {
    const { taken } = tl.frame;
    const off = taken !== null && tl.at !== null && !tl.clip && Math.abs(taken - tl.at) >= 3;
    $("tl-taken").textContent = off ? `nearest picture: ${clock(taken)}` : "";
  }

  // One picture request at a time per camera: it answers them one by one. The
  // last time asked for is fetched next; those in between are skipped.
  function preview(t) {
    tl.at = t;
    clearPicture();
    tl.frame.want = t;
    frameState(`Loading the picture from ${clock(t)}…`, true);
    if (!tl.frame.busy.has(tl.cam.id)) fetchFrame();
  }

  async function fetchFrame() {
    const f = tl.frame;
    const { cam } = tl;
    const { turn, want: t } = f;
    f.want = null;
    f.busy.add(cam.id);
    try {
      const resp = await requestFrame(cam, t, () => turn === f.turn);
      if (turn !== f.turn) return;
      if (!resp.ok) {
        let message = `The camera answered HTTP ${resp.status}.`;
        try { message = (await resp.json()).error || message; } catch { /* not JSON */ }
        throw new Error(message);
      }
      const blob = await resp.blob();
      if (turn !== f.turn) return;
      f.url = URL.createObjectURL(blob);
      if (!await Picture.show($("tl-frame"), f.url) || turn !== f.turn) return;
      const taken = Date.parse(resp.headers.get("X-Cambot-Time") || "");
      f.taken = Number.isNaN(taken) ? null : taken / 1000;
      showTaken();
      showPrivacy(resp.headers.get("X-Cambot-Privacy"));
      frameState("");
    } catch (err) {
      if (turn === f.turn) frameState(err.message);
    } finally {
      f.busy.delete(cam.id);
      // Something newer was asked of this camera meanwhile.
      if (f.want !== null && tl.cam === cam) fetchFrame();
    }
  }

  // Right after a clip is stopped the camera is still finishing it; wait.
  async function requestFrame(cam, t, wanted) {
    for (let tries = 0; ; tries++) {
      const resp = await fetch(`/api/cameras/${encodeURIComponent(cam.id)}/frame?t=${t}`,
        { headers: HEADERS, cache: "no-store" }).catch(() => { throw new Error("Could not reach the companion."); });
      if (resp.status !== 409 || tries >= 8 || !wanted()) return resp;
      await new Promise((done) => setTimeout(done, 500));
    }
  }

  function showPrivacy(value) {
    // Newer than the last sync: the setting may have changed since.
    if (tl.data && PRIVACY[value || ""]) { tl.data.sync.face_mask = value !== "off"; renderMask(); }
    const pill = $("tl-privacy");
    const entry = PRIVACY[value || ""];
    if (!entry) { pill.hidden = true; return; }
    pill.textContent = entry[0];
    pill.className = "pill " + entry[1];
    pill.hidden = false;
  }

  // Play, or pause; a paused or finished clip keeps what it has loaded.
  function play() {
    if (tl.clip) {
      if (!tl.clip.picture) clearPicture();
      if (tl.clip.playing) tl.clip.pause(); else tl.clip.play();
      return;
    }
    if (!tl.sel) return;
    clearPicture();
    openClip();
    tl.clip.play();
  }

  function openClip() {
    const clip = ClipPlayer.open(tl.cam.id, tl.sel.from, tl.sel.to, () => onClip(clip));
    tl.clip = clip;
  }

  function stopClip() {
    const { clip } = tl;
    if (!clip) return;
    tl.clip = null;
    if (tl.save && tl.save.clip === clip && clip.loading) clip.pause(); // still being downloaded
    else {
      clip.close();
      if (tl.save && tl.save.clip === clip) endSave();
    }
    tl.shown = null;
    clearPicture();
    renderClip();
  }

  // ---- downloads -----------------------------------------------------------
  // The file is made of the player's pictures, so the camera sends the range
  // once, whether it is played, downloaded or both. A download goes on when
  // another time, camera or page is chosen; its card shows on every page.
  function download() {
    if (!tl.sel || (tl.save && tl.save.clip.loading)) return;
    endSave();
    if (!tl.clip) openClip();
    tl.save = { clip: tl.clip, cam: tl.cam };
    fetchSave();
  }

  function fetchSave() {
    tl.save.clip.fetchAll();
    saveWhenLoaded();
  }

  // Finished, given up or cancelled. The clip stays if it is still on show.
  function endSave() {
    const { save } = tl;
    tl.save = null;
    if (save && save.clip !== tl.clip) save.clip.close();
    renderSave();
  }

  function renderSave() {
    const { save } = tl;
    $("tl-download").disabled = !tl.sel || Boolean(save && save.clip.loading);
    $("save-card").hidden = !save;
    if (!save) return;
    const { clip, cam } = save;
    const what = `${cam.name}, ${clock(clip.from)} – ${clock(clip.to)}`;
    const part = Math.floor((100 * (clip.loaded - clip.from)) / (clip.to - clip.from));
    $("save-text").textContent = clip.loading ? `Preparing download: ${what} (${part}%)`
      : `Could not download ${what}: ${clip.error}`;
    $("save-bar").style.width = `${part}%`;
    $("save-retry").hidden = clip.loading;
    $("save-cancel").textContent = clip.loading ? "Cancel" : "Close";
  }

  function saveWhenLoaded() {
    const { clip, cam } = tl.save;
    const file = clip.loading ? null : clip.file();
    if (!file) return renderSave();
    const d = new Date(clip.from * 1000);
    const url = URL.createObjectURL(file);
    const a = document.createElement("a");
    a.href = url;
    a.download = `${cam.id}-${dateValue(d).replaceAll("-", "")}-${clock(clip.from).replaceAll(":", "")}.mjpg`;
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
    endSave();
  }

  return { init, show, stop };
})();
