"use strict";

// Scene page (requirements A-7, A-10, P-1): the camera's watch questions
// (nouls) and their alerts, the switches that run them, the alert status, and
// the model keys. Loaded before app.js; uses its $, cameraBase and HEADERS.
//
// Everything here is a camera route through the companion's proxy. Keys are
// write-only: the page sends a key once and then shows only its last four
// characters, as the camera reports them. Alert web addresses are secrets too
// (a Slack webhook posts to a channel): the page never puts one on screen, in
// the DOM or in an error message. A saved one stays in memory only, to be sent
// back unchanged when the noul is saved again.
const Scene = (() => {
  const HEALTH_MS = 10000;
  const KEYS = [
    { name: "jev", label: "JEV (TypeSafe)", use: "Scores nouls and sends alerts.", test: true },
    { name: "openai", label: "OpenAI", use: "Captions keyframes.", test: false },
    { name: "anthropic", label: "Anthropic", use: "Not used by the camera yet.", test: false },
  ];
  const STARTERS = [
    { label: "Is a person's hand in view?",
      instructions: "Answer yes if any part of a human hand or arm is visible in the picture." },
    { label: "Is a pipette tip attached?",
      instructions: "Answer yes if a disposable tip is on the end of the pipette or pipettor." },
    { label: "Is the deck door open?",
      instructions: "Answer yes if the front door of the instrument is open or missing." },
    { label: "Is a person at the bench?",
      instructions: "Answer yes if a person is standing or sitting at the bench, even partly in view." },
  ];
  const KEY_CHECK = {
    name: "keycheck",
    label: "Is there a picture?",
    instructions: "Answer yes if the image shows anything at all.",
  };
  const NOUL_MAX = 8;

  const sc = {
    cam: null,
    turn: 0,          // goes up with each camera shown; an older answer is dropped
    timer: 0,
    nouls: [],        // as the camera stored them
    drafts: [],       // new nouls not saved yet: {label, instructions, alert:{when,url}}
  };

  const base = () => `${cameraBase(sc.cam.id)}/api/v1`;

  // fetch with the companion header; never throws. {status, data}; status 0
  // when the companion did not answer.
  async function call(path, options = {}) {
    let resp;
    try {
      resp = await fetch(`${base()}${path}`, {
        cache: "no-store",
        ...options,
        headers: { ...HEADERS, ...(options.body ? { "Content-Type": "application/json" } : {}) },
      });
    } catch {
      return { status: 0, data: null };
    }
    let data = null;
    try { data = await resp.json(); } catch { /* not JSON */ }
    return { status: resp.status, data };
  }

  const send = (method, path, body) => call(path, { method, body: JSON.stringify(body) });

  function note(id, text, bad = false) {
    const el = $(id);
    el.textContent = text;
    el.hidden = !text;
    el.className = bad ? "form-error" : "form-notice";
  }

  // A camera or proxy failure in words. Never echoes a request body.
  function failure(res, what) {
    if (res.status === 0) return `${what}: the companion did not answer.`;
    if (res.status === 401 || res.status === 400 && res.data && /token|password/i.test(res.data.error || "")) {
      return `${what}: the camera did not accept this computer's token. Add the camera again.`;
    }
    if (res.status === 404 && !(res.data && res.data.error)) {
      return `${what}: this camera's firmware does not have it. Update the firmware.`;
    }
    if (res.status === 502 && res.data && typeof res.data.error === "string" && res.data.error.length > 12) {
      return `${what}: ${res.data.error}`;  // the companion's own message: camera not answering
    }
    const detail = res.data && (res.data.detail || res.data.field || res.data.error);
    return `${what} failed (HTTP ${res.status}${detail ? `, ${detail}` : ""}).`;
  }

  // ---- show / stop ------------------------------------------------------

  function show(cam) {
    stop();
    sc.cam = cam;
    sc.drafts = [];
    const mine = ++sc.turn;
    $("sc-name").textContent = cam.name;
    for (const id of ["sc-watch-error", "sc-nouls-error", "sc-keys-error"]) note(id, "");
    $("sc-watch-on").disabled = true;
    $("sc-keep-on").disabled = true;
    loadSettings(mine);
    loadKeys(mine);
    loadNouls(mine);
    loadHealth(mine);
    sc.timer = setInterval(() => { if (!document.hidden) loadHealth(sc.turn); }, HEALTH_MS);
  }

  function stop() {
    clearInterval(sc.timer);
    sc.timer = 0;
    sc.turn++;
  }

  // ---- watch switch, keep-on, alert status --------------------------------

  async function loadSettings(mine) {
    const res = await call("/settings");
    if (mine !== sc.turn) return;
    const idx = res.status === 200 && res.data && res.data.indexing;
    if (!idx) {
      note("sc-watch-error", failure(res, "Reading the camera's settings"), true);
      return;
    }
    showSwitches(idx);
  }

  function showSwitches(idx) {
    $("sc-watch-on").checked = Boolean(idx.watch);
    $("sc-watch-on").disabled = false;
    const keep = typeof idx.keep_on === "boolean";
    $("sc-keep-on").checked = keep && idx.keep_on;
    $("sc-keep-on").disabled = !keep;
    $("sc-keep-old").hidden = keep;
  }

  async function changeSwitch(field, on) {
    const mine = sc.turn;
    $("sc-watch-on").disabled = $("sc-keep-on").disabled = true;
    note("sc-watch-error", "");
    const res = await send("POST", "/settings", { indexing: { [field]: on } });
    if (mine !== sc.turn) return;
    if (res.status !== 200 || !res.data || !res.data.indexing) {
      note("sc-watch-error", failure(res, "Changing the setting"), true);
      await loadSettings(mine);
      return;
    }
    showSwitches(res.data.indexing);
    loadHealth(mine);
  }

  const when = (unix) => new Date(unix * 1000).toLocaleString([], {
    month: "short", day: "numeric", hour: "2-digit", minute: "2-digit", second: "2-digit",
  });

  // One alert as words: time, noul, side, reply. Never the web address.
  function describe(event, failed) {
    if (!event) return "None since the camera started.";
    const parts = [when(event.at), `${event.noul} (${event.when})`];
    if (event.status) parts.push(`HTTP ${event.status}`);
    else if (failed) parts.push("no reply: the camera could not reach the web address");
    if (!failed && typeof event.latency_ms === "number") {
      parts.push(`${(event.latency_ms / 1000).toFixed(1)} s after the picture was taken`);
    }
    return parts.join(" · ");
  }

  async function loadHealth(mine) {
    const res = await call("/health");
    if (mine !== sc.turn) return;
    const h = res.status === 200 && res.data;
    const clock = $("sc-clock");
    clock.hidden = !h || h.time_synced !== false;
    if (!h) {
      $("sc-alerts").hidden = true;
      return;
    }
    $("sc-alerts").hidden = false;
    const alerts = h.alerts;
    if (!alerts) {
      $("sc-sent").textContent = "This camera's firmware does not report alerts. Update it to see them here.";
      $("sc-failed").textContent = "Not known.";
      $("sc-counts").textContent = "";
      return;
    }
    $("sc-sent").textContent = describe(alerts.last_sent, false);
    $("sc-failed").textContent = describe(alerts.last_failure, true);
    $("sc-failed").classList.toggle("bad", Boolean(alerts.last_failure));
    $("sc-counts").textContent = `${alerts.sent} sent, ${alerts.failed} failed since the camera started.`;
  }

  // ---- model keys (A-7, P-2) ----------------------------------------------

  async function loadKeys(mine) {
    const res = await call("/keys");
    if (mine !== sc.turn) return;
    if (res.status !== 200 || !res.data || !res.data.keys) {
      note("sc-keys-error", failure(res, "Reading the model keys"), true);
      renderKeys(null);
      return;
    }
    renderKeys(res.data.keys);
  }

  function keyState(k) {
    if (!k || !k.set) return "Not set";
    return k.last4 ? `Set, ends in ${k.last4}` : "Set";
  }

  function renderKeys(keys) {
    const list = $("sc-keys");
    list.replaceChildren();
    for (const key of KEYS) {
      const k = keys && keys[key.name];
      const row = document.createElement("li");
      row.className = "key-row";
      row.dataset.key = key.name;
      const head = document.createElement("div");
      head.className = "key-head";
      const name = document.createElement("strong");
      name.textContent = key.label;
      const st = document.createElement("span");
      st.className = "pill " + (k && k.set ? "ok" : "warn");
      st.textContent = keys ? keyState(k) : "Not known";
      const use = document.createElement("span");
      use.className = "muted";
      use.textContent = key.use;
      head.append(name, st, use);

      const tools = document.createElement("div");
      tools.className = "key-tools";
      const input = document.createElement("input");
      input.type = "password";
      input.autocomplete = "off";
      input.spellcheck = false;
      input.placeholder = k && k.set ? "Paste a new key to replace it" : "Paste the key";
      input.setAttribute("aria-label", `${key.label} key`);
      const save = button("Save", "btn-small btn-primary", () => saveKey(key, input, out));
      const clear = button("Clear", "btn-small btn-quiet", () => clearKey(key, out));
      clear.disabled = !(k && k.set);
      tools.append(input, save, clear);
      if (key.test) tools.append(button("Test", "btn-small", (b) => testKey(b, out)));
      const out = document.createElement("p");
      out.className = "form-notice";
      out.hidden = true;
      out.setAttribute("role", "status");
      row.append(head, tools, out);
      list.append(row);
    }
  }

  function button(text, cls, onClick) {
    const b = document.createElement("button");
    b.type = "button";
    b.className = `btn ${cls}`;
    b.textContent = text;
    b.addEventListener("click", () => onClick(b));
    return b;
  }

  function say(el, text, bad = false) {
    el.textContent = text;
    el.hidden = !text;
    el.className = bad ? "form-error" : "form-notice";
  }

  async function saveKey(key, input, out) {
    const value = input.value.trim();
    input.value = "";  // the page keeps no copy
    if (!value) return say(out, "Paste a key first.", true);
    if (/\s/.test(value) || value.length > 199) {
      return say(out, "That does not look like a key: no spaces, at most 199 characters.", true);
    }
    const mine = sc.turn;
    say(out, "Saving…");
    const res = await send("PUT", `/keys/${key.name}`, { key: value });
    if (mine !== sc.turn) return;
    if (res.status !== 200) return say(out, failure(res, "Saving the key"), true);
    renderKeys(res.data.keys);
    const row = $("sc-keys").querySelector(`[data-key="${key.name}"] .form-notice`);
    say(row, key.test ? "Saved on the camera. Press Test to check it." : "Saved on the camera.");
  }

  async function clearKey(key, out) {
    if (!confirm(`Remove the ${key.label} key from ${sc.cam.name}?`)) return;
    const mine = sc.turn;
    const res = await call(`/keys/${key.name}`, { method: "DELETE" });
    if (mine !== sc.turn) return;
    if (res.status !== 200) return say(out, failure(res, "Removing the key"), true);
    renderKeys(res.data.keys);
    say($("sc-keys").querySelector(`[data-key="${key.name}"] .form-notice`), "Removed from the camera.");
  }

  // What a failed noul test means, in words a person can act on.
  function testProblem(res) {
    const d = res.data || {};
    if (res.status === 409 && d.error === "no_key") return "The camera has no JEV key. Paste it above and save it.";
    if (res.status === 502 && d.error === "model") {
      const status = d.status ? ` (HTTP ${d.status})` : "";
      return {
        key: `JEV refused the key${status}. Check that it is copied whole, and not revoked.`,
        credit: `JEV says the account is out of credit${status}.`,
        limit: `JEV says too many requests or the quota is used up${status}. Try again in a minute.`,
        not_found: `JEV did not find the model the camera asks for${status}. The firmware may be too old.`,
        server: `JEV had a problem of its own${status}. Try again later.`,
        network: "The camera could not reach JEV: check that its network allows HTTPS to api.typesafe.ai.",
        request: `JEV did not accept the request${status}.`,
        reply: "JEV answered without a score. Try again.",
      }[d.reason] || "JEV did not give a score.";
    }
    if (res.status === 503 && d.error === "no_frame") return "The camera has no live picture to test with.";
    if (res.status === 503 && d.error === "privacy") return "Face masking failed on this picture, so nothing was sent. Try again.";
    if (res.status === 503 && d.error === "busy") return "The camera is testing another noul. Try again in a moment.";
    if (res.status === 504) return "JEV did not answer within 45 s.";
    if (res.status === 400 && d.error === "noul") return `The camera did not accept the noul: ${d.detail || "check its fields"}.`;
    return failure(res, "The test");
  }

  async function testKey(btn, out) {
    const mine = sc.turn;
    btn.disabled = true;
    say(out, "Asking JEV about the live picture… (up to 45 s)");
    const started = performance.now();
    const res = await send("POST", "/nouls/test", { noul: KEY_CHECK });
    btn.disabled = false;
    if (mine !== sc.turn) return;
    if (res.status === 200) {
      say(out, `The key works: JEV answered in ${((performance.now() - started) / 1000).toFixed(1)} s.`);
    } else {
      say(out, testProblem(res), true);
    }
  }

  // ---- nouls (A-10, P-1) --------------------------------------------------

  async function loadNouls(mine) {
    const res = await call("/nouls");
    if (mine !== sc.turn) return;
    if (res.status !== 200 || !Array.isArray(res.data)) {
      note("sc-nouls-error", failure(res, "Reading the nouls"), true);
      sc.nouls = [];
    } else {
      sc.nouls = res.data;
    }
    renderNouls();
  }

  function slug(label) {
    let made = label.toLowerCase().replace(/[^a-z0-9]+/g, "_").replace(/^_+|_+$/g, "").slice(0, 24);
    if (!made || made === "test") made = "noul";
    const taken = new Set(sc.nouls.map((n) => n.name));
    let name = made;
    for (let i = 2; taken.has(name); i++) name = `${made.slice(0, 24)}_${i}`;
    return name;
  }

  function renderNouls() {
    const list = $("sc-nouls");
    list.replaceChildren();
    for (const noul of sc.nouls) list.append(card(noul, null));
    sc.drafts.forEach((draft) => list.append(card(null, draft)));
    $("sc-nouls-empty").hidden = sc.nouls.length + sc.drafts.length > 0;
    const full = sc.nouls.length + sc.drafts.length >= NOUL_MAX;
    for (const b of document.querySelectorAll("#sc-starters button")) b.disabled = full;
  }

  function field(labelText, control) {
    const label = document.createElement("label");
    label.className = "field";
    const span = document.createElement("span");
    span.textContent = labelText;
    label.append(span, control);
    return label;
  }

  // One noul: a saved one (noul) or a new one (draft).
  function card(noul, draft) {
    const src = noul || draft;
    const li = document.createElement("li");
    li.className = "noul-card";
    if (noul) li.dataset.noul = noul.name;

    const label = document.createElement("input");
    label.maxLength = 95;
    label.value = src.label || "";
    label.placeholder = "Is a person's hand in view?";
    const instructions = document.createElement("textarea");
    instructions.maxLength = 239;
    instructions.rows = 2;
    instructions.value = src.instructions || "";
    instructions.placeholder = "What counts as yes, in a sentence.";

    const saved = Boolean(noul && noul.alert && noul.alert.url);
    const url = document.createElement("input");
    url.type = "password";  // a webhook posts to a channel: keep it off the screen
    url.autocomplete = "off";
    url.spellcheck = false;
    url.placeholder = saved ? "Saved (hidden). Paste a new address to replace it." : "https://hooks.slack.com/services/…";
    if (draft && draft.alert && draft.alert.url) url.value = draft.alert.url;
    const side = document.createElement("select");
    side.innerHTML = '<option value="yes">when the answer turns yes</option><option value="no">when the answer turns no</option>';
    side.value = (src.alert && src.alert.when) || "yes";
    const remove = document.createElement("label");
    remove.className = "toggle";
    const removeBox = document.createElement("input");
    removeBox.type = "checkbox";
    remove.append(removeBox, " Turn off this alert");
    remove.hidden = !saved;

    const alertBox = document.createElement("div");
    alertBox.className = "noul-alert";
    // How to make a Telegram address. The token is in the address: it stays hidden like a webhook.
    const telegram = document.createElement("details");
    telegram.className = "muted";
    telegram.innerHTML = "<summary>Send to Telegram</summary>"
      + "<p>In Telegram, message @BotFather, send <code>/newbot</code> and copy the token. Send your bot a message, then open "
      + "<code>https://api.telegram.org/bot&lt;TOKEN&gt;/getUpdates</code> and copy <code>chat.id</code>. Paste "
      + "<code>https://api.telegram.org/bot&lt;TOKEN&gt;/sendMessage?chat_id=&lt;CHAT_ID&gt;</code> above.</p>";
    alertBox.append(field("Alert web address (Slack incoming webhook, Telegram bot or any HTTPS address)", url),
      telegram, field("Send an alert", side), remove);

    const out = document.createElement("p");
    out.hidden = true;
    out.setAttribute("role", "status");
    const tools = document.createElement("div");
    tools.className = "noul-tools";
    const read = () => ({ label: label.value.trim(), instructions: instructions.value.trim(),
      url: url.value.trim(), when: side.value, remove: removeBox.checked });
    tools.append(
      button(noul ? "Save" : "Add to camera", "btn-small btn-primary", (b) => saveNoul(b, noul, draft, read(), out)),
      button("Test on the live picture", "btn-small", (b) => testNoul(b, noul, read(), out)),
      noul ? button("Delete", "btn-small btn-quiet", () => deleteNoul(noul, out))
        : button("Cancel", "btn-small btn-quiet", () => { sc.drafts.splice(sc.drafts.indexOf(draft), 1); renderNouls(); }),
    );
    if (draft) {
      // Keep what is typed if the list is drawn again.
      label.addEventListener("input", () => { draft.label = label.value; });
      instructions.addEventListener("input", () => { draft.instructions = instructions.value; });
      url.addEventListener("input", () => { draft.alert = { ...(draft.alert || {}), url: url.value }; });
      side.addEventListener("change", () => { draft.alert = { ...(draft.alert || {}), when: side.value }; });
    }
    const meta = document.createElement("p");
    meta.className = "muted noul-meta";
    if (noul) {
      const ex = (noul.examples || []).length;
      meta.textContent = `Name ${noul.name}${ex ? ` · ${ex} example picture${ex > 1 ? "s" : ""}` : ""}`
        + (saved ? ` · alerts ${noul.alert.when === "no" ? "when no" : "when yes"}` : " · no alert");
    } else {
      meta.textContent = "New, not on the camera yet.";
    }
    li.append(field("Question", label), field("What counts as yes", instructions), alertBox, meta, tools, out);
    if (noul && typeof Examples !== "undefined") li.append(Examples.box(noul, examplesHooks));
    return li;
  }

  // What examples.js needs from this page (A-10): the camera, the page turn,
  // and a redraw once a noul's examples changed on the camera.
  const examplesHooks = {
    base,
    turn: () => sc.turn,
    async onChange(name, text) {
      const mine = sc.turn;
      await loadNouls(mine);
      const out = $("sc-nouls").querySelector(`[data-noul="${name}"] .noul-examples [role=status]`);
      if (out && mine === sc.turn) say(out, text);
    },
  };

  // The noul to send: the saved one with its examples and box, and the edits.
  function build(noul, v) {
    if (!v.label) return { problem: "Write the question first." };
    if (!v.instructions) return { problem: "Say what counts as yes." };
    if (v.url && !/^https:\/\/[^\s"\\]{4,291}$/.test(v.url)) {
      return { problem: "The alert web address must start with https:// and have no spaces." };
    }
    const body = noul ? { ...noul } : { name: slug(v.label), examples: [] };
    body.label = v.label;
    body.instructions = v.instructions;
    delete body.alert;
    const keepUrl = noul && noul.alert && noul.alert.url && !v.remove ? noul.alert.url : "";
    if (v.url || keepUrl) body.alert = { when: v.when, url: v.url || keepUrl };
    return { body };
  }

  async function saveNoul(btn, noul, draft, v, out) {
    const { body, problem } = build(noul, v);
    if (problem) return say(out, problem, true);
    const mine = sc.turn;
    btn.disabled = true;
    say(out, "Saving…");
    const res = noul ? await send("PUT", `/nouls/${encodeURIComponent(noul.name)}`, body)
      : await send("POST", "/nouls", body);
    btn.disabled = false;
    if (mine !== sc.turn) return;
    if (res.status !== 200 && res.status !== 201) {
      const d = res.data || {};
      const why = d.error === "full" ? "The camera holds at most 8 nouls."
        : d.error === "exists" ? "A noul with this name is already on the camera."
          : d.error === "noul" && d.detail ? `The camera did not accept it: ${d.detail}.`
            : failure(res, "Saving the noul");
      return say(out, why, true);
    }
    if (draft) sc.drafts.splice(sc.drafts.indexOf(draft), 1);
    await loadNouls(mine);
    const saved = $("sc-nouls").querySelector(`[data-noul="${body.name}"] [role=status]`);
    if (saved) {
      say(saved, body.alert && !$("sc-watch-on").checked
        ? "Saved. Turn on Watch above for the camera to score it and send alerts."
        : "Saved on the camera.");
    }
  }

  async function testNoul(btn, noul, v, out) {
    const { body, problem } = build(noul, v);
    if (problem) return say(out, problem, true);
    delete body.alert;  // a test never sends an alert
    const mine = sc.turn;
    btn.disabled = true;
    say(out, "Asking JEV about the live picture… (up to 45 s)");
    const res = await send("POST", "/nouls/test", { noul: body });
    btn.disabled = false;
    if (mine !== sc.turn) return;
    if (res.status !== 200 || !res.data) return say(out, testProblem(res), true);
    const score = Number(res.data.score);
    say(out, `${res.data.yes ? "Yes" : "No"} on the live picture (score ${score.toFixed(2)}; 0.5 or more is yes).`);
  }

  async function deleteNoul(noul, out) {
    if (!confirm(`Delete "${noul.label}" from ${sc.cam.name}? Its example pictures are deleted too.`)) return;
    const mine = sc.turn;
    const res = await call(`/nouls/${encodeURIComponent(noul.name)}`, { method: "DELETE" });
    if (mine !== sc.turn) return;
    if (res.status !== 200 && res.status !== 204) return say(out, failure(res, "Deleting the noul"), true);
    await loadNouls(mine);
  }

  function addDraft(starter) {
    if (sc.nouls.length + sc.drafts.length >= NOUL_MAX) return;
    sc.drafts.push({ label: starter ? starter.label : "", instructions: starter ? starter.instructions : "",
      alert: { when: "yes", url: "" } });
    renderNouls();
    const last = $("sc-nouls").lastElementChild;
    if (last) last.querySelector(starter ? "input[type=password]" : "input").focus();
  }

  function init() {
    $("sc-watch-on").addEventListener("change", (e) => changeSwitch("watch", e.target.checked));
    $("sc-keep-on").addEventListener("change", (e) => changeSwitch("keep_on", e.target.checked));
    $("sc-add").addEventListener("click", () => addDraft(null));
    const starters = $("sc-starters");
    for (const s of STARTERS) {
      starters.append(button(s.label, "btn-small", () => addDraft(s)));
    }
  }

  return { init, show, stop, testProblem, build: (noul, v) => build(noul, v), describe };
})();
