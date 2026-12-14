// Timeline page (requirement A-9): one day of a camera's history, from the
// companion's local copy (A-12). Loaded before app.js; uses its $ and api().
//
// Each hour is a row. A row shows the minutes the camera recorded, motion at
// each keyframe, keyframes with a caption, and keyframes where a noul
// (watch question) scored yes. Hover to scrub (the caption comes from the
// local copy, nothing is asked of the camera), click to load the recorded
// picture, drag to choose a range to play or download.
//
// Companion routes, not camera routes: the history lives in the companion.
// (When the camera serves this bundle itself, A-14, this page needs the
// camera's own history API first.)
"use strict";

const Timeline = (() => {
  const REFRESH_MS = 30000;
  const STEP_S = 10;
  const MAX_CLIP_S = 600;
  const YES = 0.5;
  const dayMs = 86400000;

  const tl = {
    cam: null,
    day: null,           // local midnight (Date) of the day shown
    data: null,
    rows: [],            // [{start, end, canvas}]
    timer: 0,
    token: 0,
    sel: null,           // {from, to} Unix seconds
    at: null,            // previewed time, Unix seconds
    hover: null,
    drag: null,
    frame: { url: "", busy: false, want: null },
    playing: false,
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
  const span = (a, b) => {
    const s = Math.round(b - a);
    if (s < 60) return `${s} s`;
    const m = Math.floor(s / 60);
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
    $("tl-clear").addEventListener("click", () => { stopClip(); tl.sel = null; tl.at = null; renderDetail(); draw(); });
    $("tl-back").addEventListener("click", () => step(-STEP_S));
    $("tl-fwd").addEventListener("click", () => step(STEP_S));
    $("tl-jump").addEventListener("click", () => {
      const last = tl.data && tl.data.history.last;
      if (last) setDay(midnight(new Date((last - 1) * 1000)));
    });
    const board = $("tl-day");
    board.addEventListener("pointermove", onMove);
    board.addEventListener("pointerleave", () => { tl.hover = null; $("tl-tip").hidden = true; draw(); });
    board.addEventListener("pointerdown", onDown);
    board.addEventListener("pointerup", onUp);
    board.addEventListener("keydown", onKey);
    window.addEventListener("resize", () => { if (tl.cam) layout(); });
    try {
      $("tl-zone").textContent = `Times in ${Intl.DateTimeFormat().resolvedOptions().timeZone}`;
    } catch { /* no zone name */ }
  }

  function show(cam) {
    const changed = !tl.cam || tl.cam.id !== cam.id;
    tl.cam = cam;
    $("tl-name").textContent = cam.name;
    if (changed || !tl.day) {
      tl.day = midnight(new Date());
      tl.sel = null;
      tl.at = null;
      tl.data = null;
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
    tl.sel = null;
    tl.at = null;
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
    // Keep today current; past days change only while the first copy runs.
    const sync = tl.data && tl.data.sync;
    if (to > Date.now() / 1000 || (sync && !sync.caught_up)) {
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
    draw();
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
      list.append(notice("info", "Indexing is off on this camera, so there are no new captions, noul scores or motion levels: "
        + "the camera writes keyframes only while indexing or watch questions are on. Recorded minutes still show."));
    }
    if (d.thinned) {
      list.append(notice("info", "This day has more keyframes than the page draws at once; some keyframes without a caption are left out."));
    }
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

  // ---- the day board -----------------------------------------------------
  function layout() {
    const board = $("tl-day");
    board.replaceChildren();
    tl.rows = [];
    const end = secs(addDays(tl.day, 1));
    // Real hour starts, so a 23- or 25-hour day (DST) gets the right rows.
    for (let t = secs(tl.day); t < end; t += 3600) {
      const row = document.createElement("div");
      row.className = "tl-row";
      const label = document.createElement("span");
      label.className = "tl-hour";
      label.textContent = clock(t, false);
      const canvas = document.createElement("canvas");
      canvas.className = "tl-track";
      row.append(label, canvas);
      board.append(row);
      tl.rows.push({ start: t, end: Math.min(t + 3600, end), canvas });
    }
    draw();
  }

  function draw() {
    if (!tl.rows.length) return;
    const c = colors();
    const d = tl.data;
    const ratio = window.devicePixelRatio || 1;
    const minutes = new Map((d ? d.minutes : []).map((m) => [m.t, m.frames]));
    const records = d ? d.records : [];
    let peak = 0.05;
    for (const r of records) if (typeof r.motion === "number" && r.motion > peak) peak = r.motion;
    const now = Date.now() / 1000;
    let ri = 0;
    for (const row of tl.rows) {
      const cv = row.canvas;
      const w = cv.clientWidth;
      const h = cv.clientHeight;
      if (!w || !h) continue;
      if (cv.width !== Math.round(w * ratio)) { cv.width = Math.round(w * ratio); cv.height = Math.round(h * ratio); }
      const g = cv.getContext("2d");
      g.setTransform(ratio, 0, 0, ratio, 0, 0);
      g.clearRect(0, 0, w, h);
      const x = (t) => ((t - row.start) / 3600) * w;
      g.fillStyle = c.bg;
      g.fillRect(0, 0, w, h);
      if (row.start > now) {  // still to come: an outline only
        g.clearRect(0, 0, w, h);
        g.strokeStyle = c.border;
        g.strokeRect(0.5, 0.5, w - 1, h - 1);
        continue;
      }
      // recorded minutes
      g.fillStyle = c.rec;
      g.globalAlpha = 0.28;
      for (let m = row.start - (row.start % 60); m < row.end; m += 60) {
        if (minutes.has(m)) g.fillRect(x(m), 0, Math.max(1, w / 60 - 0.5), h);
      }
      g.globalAlpha = 1;
      // motion bars, caption ticks and noul markers
      while (ri < records.length && records[ri].t < row.start) ri++;
      for (let i = ri; i < records.length && records[i].t < row.end; i++) {
        const r = records[i];
        const px = x(r.t);
        if (typeof r.motion === "number") {
          const bh = Math.max(1.5, Math.min(1, r.motion / peak) * (h - 6));
          g.fillStyle = c.rec;
          g.fillRect(px - 0.75, h - bh, 1.5, bh);
        }
        if (r.caption) {
          g.fillStyle = c.muted;
          g.fillRect(px - 1, 0, 2, 4);
        }
        if (Object.values(r.nouls || {}).some((s) => s >= YES)) {
          g.fillStyle = c.warn;
          g.beginPath();
          g.arc(px, 6, 3, 0, Math.PI * 2);
          g.fill();
        }
      }
      // selection, preview time, hover
      const sel = tl.drag ? norm(tl.drag.from, tl.drag.to) : tl.sel;
      if (sel && sel.to > row.start && sel.from < row.end) {
        const a = x(Math.max(sel.from, row.start));
        const b = x(Math.min(sel.to, row.end));
        g.fillStyle = c.text;
        g.globalAlpha = 0.14;
        g.fillRect(a, 0, Math.max(2, b - a), h);
        g.globalAlpha = 1;
      }
      for (const [t, color, width] of [[tl.at, c.text, 2], [tl.hover, c.muted, 1]]) {
        if (t !== null && t >= row.start && t < row.end) {
          g.fillStyle = color;
          g.fillRect(x(t) - width / 2, 0, width, h);
        }
      }
    }
  }

  function norm(a, b) {
    return a <= b ? { from: a, to: b } : { from: b, to: a };
  }

  function timeAt(event) {
    let best = null;
    for (const row of tl.rows) {
      const r = row.canvas.getBoundingClientRect();
      if (event.clientY >= r.top - 2 && event.clientY <= r.bottom + 2) {
        const f = Math.min(1, Math.max(0, (event.clientX - r.left) / r.width));
        best = Math.round(row.start + f * (row.end - row.start));
        break;
      }
    }
    if (best !== null) best = Math.min(best, Math.floor(Date.now() / 1000));
    return best;
  }

  function nearestRecord(t, within = 90) {
    const recs = tl.data ? tl.data.records : [];
    let lo = 0;
    let hi = recs.length;
    while (lo < hi) { const mid = (lo + hi) >> 1; if (recs[mid].t < t) lo = mid + 1; else hi = mid; }
    let best = null;
    for (const i of [lo - 1, lo]) {
      if (i >= 0 && i < recs.length && Math.abs(recs[i].t - t) <= within
        && (!best || Math.abs(recs[i].t - t) < Math.abs(best.t - t))) best = recs[i];
    }
    return best;
  }

  function recordedAt(t) {
    const m = Math.floor(t / 60) * 60;
    return Boolean(tl.data && tl.data.minutes.some((x) => x.t === m));
  }

  function onMove(event) {
    const t = timeAt(event);
    tl.hover = t;
    if (tl.drag && t !== null) {
      tl.drag.to = t;
      if (Math.abs(tl.drag.to - tl.drag.from) >= 5) tl.drag.moved = true;
    }
    const tip = $("tl-tip");
    if (t === null) { tip.hidden = true; draw(); return; }
    const rec = nearestRecord(t);
    let text = clock(t);
    if (tl.drag && tl.drag.moved) {
      const s = norm(tl.drag.from, tl.drag.to);
      text = `${clock(s.from)} – ${clock(s.to)} (${span(s.from, s.to)})`;
    } else if (rec && rec.caption) {
      text += ` · ${rec.caption}`;
    } else if (!recordedAt(t)) {
      text += " · nothing recorded";
    }
    tip.textContent = text;
    const box = $("tl-board").getBoundingClientRect();
    tip.style.left = `${Math.min(event.clientX - box.left + 12, box.width - 260)}px`;
    tip.style.top = `${event.clientY - box.top + 16}px`;
    tip.hidden = false;
    draw();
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
    $("tl-at").textContent = tl.playing ? "Playing" : tl.at !== null ? clock(tl.at) : "";
    $("tl-back").disabled = tl.playing;
    $("tl-fwd").disabled = tl.playing;
    const sel = tl.sel;
    $("tl-range").textContent = sel ? `${clock(sel.from)} – ${clock(sel.to)} (${span(sel.from, sel.to)})` : "Nothing selected.";
    $("tl-play").disabled = !sel;
    $("tl-download").disabled = !sel;
    $("tl-play").textContent = tl.playing ? "Stop" : "Play";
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
      cap.textContent = r.caption || (typeof r.motion === "number" ? `Motion ${Math.round(r.motion * 100)}%` : "Keyframe");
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
      btn.addEventListener("click", () => { stopClip(); preview(r.t); renderDetail(); draw(); });
      li.append(btn);
      list.append(li);
    }
  }

  function frameState(text) {
    $("tl-frame-state").textContent = text;
    $("tl-frame-state").hidden = !text;
  }

  // One picture request at a time: the camera scans its card for each one.
  function preview(t) {
    tl.at = t;
    tl.frame.want = t;
    if (!tl.frame.busy) fetchFrame();
  }

  async function fetchFrame() {
    const f = tl.frame;
    const t = f.want;
    const cam = tl.cam;
    if (t === null || !cam) return;
    f.want = null;
    f.busy = true;
    frameState("Loading picture…");
    try {
      const resp = await fetch(`/api/cameras/${encodeURIComponent(cam.id)}/frame?t=${t}`,
        { headers: HEADERS, cache: "no-store" });
      if (!resp.ok) {
        let message = `The camera answered HTTP ${resp.status}.`;
        try { message = (await resp.json()).error || message; } catch { /* not JSON */ }
        throw new Error(message);
      }
      const blob = await resp.blob();
      if (tl.cam !== cam || tl.playing) return;
      const url = URL.createObjectURL(blob);
      $("tl-frame").src = url;
      if (f.url) URL.revokeObjectURL(f.url);
      f.url = url;
      showPrivacy(resp.headers.get("X-Cambot-Privacy"));
      frameState("");
    } catch (err) {
      if (tl.cam === cam && !tl.playing) {
        $("tl-frame").removeAttribute("src");
        $("tl-privacy").hidden = true;
        frameState(err.message);
      }
    } finally {
      f.busy = false;
      if (f.want !== null) fetchFrame();
    }
  }

  function showPrivacy(value) {
    const pill = $("tl-privacy");
    const entry = PRIVACY[value || ""];
    if (!entry) { pill.hidden = true; return; }
    pill.textContent = entry[0];
    pill.className = "pill " + entry[1];
    pill.hidden = false;
  }

  async function clipUrl(download) {
    const error = $("tl-clip-error");
    error.hidden = true;
    try {
      const data = await api(`/api/cameras/${encodeURIComponent(tl.cam.id)}/clip`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ from: tl.sel.from, to: tl.sel.to, download }),
      });
      return data.url;
    } catch (err) {
      error.textContent = err.message;
      error.hidden = false;
      return "";
    }
  }

  async function play() {
    if (tl.playing) { stopClip(); renderDetail(); return; }
    if (!tl.sel) return;
    const url = await clipUrl(false);
    if (!url) return;
    tl.playing = true;
    tl.at = tl.sel.from;
    frameState("");
    $("tl-privacy").hidden = true;
    const img = $("tl-frame");
    img.onerror = () => { if (tl.playing) { stopClip(); frameState("The clip stopped. The camera may be busy or offline."); renderDetail(); } };
    img.src = url;
    renderDetail();
    draw();
  }

  function stopClip() {
    if (!tl.playing) return;
    tl.playing = false;
    const img = $("tl-frame");
    img.onerror = null;
    img.removeAttribute("src");  // closes the stream
    if (tl.frame.url) img.src = tl.frame.url;
  }

  async function download() {
    if (!tl.sel) return;
    const url = await clipUrl(true);
    if (!url) return;
    const a = document.createElement("a");
    a.href = url;
    a.download = "";
    document.body.append(a);
    a.click();
    a.remove();
  }

  return { init, show, stop };
})();
