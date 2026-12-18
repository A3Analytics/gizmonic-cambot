"use strict";

// Example pictures for a noul (requirement A-10): yes and no pictures of this
// scene that JEV scores every picture against. Loaded before scene.js, which
// puts Examples.box(...) in each saved noul's card; uses app.js's cameraBase
// and HEADERS, and Picture.
//
// An example is two things on the camera: the JPEG, stored with
// PUT /api/v1/nouls/{name}/examples/{id}, and {id, polarity} in the noul's
// `examples` list. The indexer sends only pictures that are listed, so a new
// picture is stored first and listed second, and a removed one is unlisted
// first and its file deleted second. Unless the owner turned face masking
// off, the camera masks faces in every example before it stores it.
const Examples = (() => {
  const MAX = 4;                 // CAMBOT_NOUL_EXAMPLE_MAX
  const LIMIT = 80 * 1024;       // CAMBOT_NOUL_JPEG_MAX
  const TARGET = 70 * 1024;      // room for the camera's masking to re-encode
  const WIDTH = 640, HEIGHT = 480;  // the camera's own pictures (VGA)
  const ID_MAX = 31;

  // ---- pure helpers (tested in node) --------------------------------------

  // The size that fits w x h inside the camera's picture, never larger.
  function fit(w, h, maxW = WIDTH, maxH = HEIGHT) {
    const scale = Math.min(1, maxW / w, maxH / h);
    return { w: Math.max(1, Math.round(w * scale)), h: Math.max(1, Math.round(h * scale)) };
  }

  // A new id the noul does not use: "yes-<time>" or "no-<time>".
  function newId(polarity, taken, now = Date.now()) {
    const used = new Set(taken.map((e) => e.id));
    for (let n = now; ; n++) {
      const id = `${polarity}-${n.toString(36)}`.slice(0, ID_MAX);
      if (!used.has(id)) return id;
    }
  }

  // The noul as it should be stored with one example changed: added (polarity
  // and id), switched (id, new polarity) or removed (id, null). Never changes
  // the noul it is given.
  function withExample(noul, id, polarity) {
    const list = (noul.examples || []).filter((e) => e.id !== id);
    const old = (noul.examples || []).findIndex((e) => e.id === id);
    if (polarity) {
      const one = { id, polarity };
      if (old >= 0) list.splice(old, 0, one); else list.push(one);
    }
    return { ...noul, examples: list };
  }

  const isJpeg = (bytes) => bytes.length > 3 && bytes[0] === 0xff && bytes[1] === 0xd8;

  // ---- talking to the camera ----------------------------------------------

  let ctx = null;  // {base, turn, onChange}: set by box() for each card

  async function fetchCam(path, options = {}) {
    try {
      return await fetch(`${ctx.base()}${path}`, { cache: "no-store", ...options,
        headers: { ...HEADERS, ...(options.headers || {}) } });
    } catch {
      return null;
    }
  }

  async function reason(resp, what) {
    if (!resp) return `${what}: the companion did not answer.`;
    let text = "";
    try { text = (await resp.text()).trim(); } catch { /* no body */ }
    let detail = text;
    try { const d = JSON.parse(text); detail = d.error || d.detail || ""; } catch { /* plain text */ }
    if (resp.status === 401) return `${what}: the camera did not accept this computer's token. Add the camera again.`;
    if (resp.status === 503 && resp.headers.get("X-Cambot-Live") === "paused") {
      return `${what}: the camera is busy with another request. Try again in a moment.`;
    }
    detail = String(detail).slice(0, 120);
    return `${what} failed (HTTP ${resp.status}${detail ? `, ${detail}` : ""}).`;
  }

  // Bytes the camera takes: the JPEG as it is when it already fits, otherwise
  // drawn again at the camera's size, as JPEG, smaller until it fits.
  async function prepare(blob) {
    const bytes = new Uint8Array(await blob.arrayBuffer());
    if (isJpeg(bytes) && bytes.length <= TARGET && blob.type !== "image/png" && !blob.name) {
      return new Blob([bytes], { type: "image/jpeg" });  // a live frame: send it unchanged
    }
    let image;
    try {
      image = await createImageBitmap(blob);
    } catch {
      throw new Error("That file is not a picture this browser can read. Use a JPEG or PNG.");
    }
    const size = fit(image.width, image.height);
    const canvas = document.createElement("canvas");
    canvas.width = size.w;
    canvas.height = size.h;
    const draw = canvas.getContext("2d");
    draw.fillStyle = "#fff";  // a PNG's see-through parts become white, not black
    draw.fillRect(0, 0, size.w, size.h);
    draw.drawImage(image, 0, 0, size.w, size.h);
    if (image.close) image.close();
    for (const quality of [0.85, 0.75, 0.65, 0.5, 0.4]) {
      const out = await new Promise((resolve) => canvas.toBlob(resolve, "image/jpeg", quality));
      if (out && out.size <= TARGET) return out;
    }
    throw new Error("The picture is still over 80 KB after shrinking it. Try a simpler picture.");
  }

  // Store the picture, then list it. Undoes the first step if the second fails.
  async function add(noul, polarity, getBlob, out) {
    if ((noul.examples || []).length >= MAX) return say(out, `A noul holds at most ${MAX} example pictures.`, true);
    const mine = ctx.turn();
    const c = ctx;
    say(out, "Preparing the picture…");
    let jpeg;
    try {
      jpeg = await prepare(await getBlob());
    } catch (err) {
      return say(out, err.message, true);
    }
    if (mine !== c.turn()) return;
    say(out, "Sending it to the camera…");
    const id = newId(polarity, noul.examples || []);
    const where = `/nouls/${encodeURIComponent(noul.name)}`;
    const put = await fetchCam(`${where}/examples/${id}`, { method: "PUT", body: jpeg,
      headers: { "Content-Type": "image/jpeg" } });
    if (!put || put.status !== 200) return say(out, await reason(put, "Storing the picture"), true);
    const next = withExample(noul, id, polarity);
    const saved = await fetchCam(where, { method: "PUT", body: JSON.stringify(next),
      headers: { "Content-Type": "application/json" } });
    if (!saved || saved.status !== 200) {
      const why = await reason(saved, "Adding the picture to the noul");
      await fetchCam(`${where}/examples/${id}`, { method: "DELETE" });
      return say(out, why, true);
    }
    if (mine !== c.turn()) return;
    c.onChange(noul.name, `Added a ${polarity} example. Test uses it now; Watch uses it from the next picture.`);
  }

  async function change(noul, id, polarity, out) {
    const mine = ctx.turn();
    const c = ctx;
    const where = `/nouls/${encodeURIComponent(noul.name)}`;
    say(out, polarity ? "Switching…" : "Deleting…");
    const saved = await fetchCam(where, { method: "PUT", body: JSON.stringify(withExample(noul, id, polarity)),
      headers: { "Content-Type": "application/json" } });
    if (!saved || saved.status !== 200) {
      return say(out, await reason(saved, polarity ? "Switching the side" : "Deleting the picture"), true);
    }
    if (!polarity) await fetchCam(`${where}/examples/${id}`, { method: "DELETE" });  // a 404 is fine
    if (mine !== c.turn()) return;
    c.onChange(noul.name, polarity ? `Now a ${polarity} example.` : "Deleted the example picture.");
  }

  async function liveFrame() {
    const resp = await fetchCam("/frame.jpg");
    if (!resp || !resp.ok) throw new Error(await reason(resp, "Getting the live picture"));
    const privacy = resp.headers.get("X-Cambot-Privacy");
    if (privacy === "dropped") throw new Error("Face masking failed on the live picture, so it was not kept. Try again.");
    return resp.blob();
  }

  function say(el, text, bad = false) {
    el.textContent = text;
    el.hidden = !text;
    el.className = bad ? "form-error" : "form-notice";
  }

  function button(text, onClick) {
    const b = document.createElement("button");
    b.type = "button";
    b.className = "btn btn-small";
    b.textContent = text;
    b.addEventListener("click", () => onClick(b));
    return b;
  }

  // Busy while one change is on its way: a second click would race it.
  function busy(root, on) {
    for (const b of root.querySelectorAll("button, select")) b.disabled = on || b.dataset.full === "1";
  }

  // ---- the box in a noul's card -------------------------------------------

  // The example pictures of a saved noul, and the buttons that add them.
  // options: {base: () => camera API base, turn: () => page turn, onChange}.
  function box(noul, options) {
    ctx = options;
    const c = options;
    const wrap = document.createElement("div");
    wrap.className = "noul-examples";
    const list = (noul.examples || []);
    const head = document.createElement("p");
    head.className = "noul-examples-head";
    head.textContent = `Example pictures (${list.length} of ${MAX})`;
    const hint = document.createElement("span");
    hint.className = "muted";
    hint.textContent = list.length ? "" : " JEV compares every picture with these. Add a yes and a no.";
    head.append(hint);

    const out = document.createElement("p");
    out.hidden = true;
    out.setAttribute("role", "status");
    const run = async (work) => {
      ctx = c;
      busy(wrap, true);
      try { await work(); } finally { busy(wrap, false); }
    };

    const thumbs = document.createElement("ul");
    thumbs.className = "example-list";
    for (const ex of list) {
      const li = document.createElement("li");
      li.className = `example ${ex.polarity === "no" ? "no" : "yes"}`;
      const img = document.createElement("img");
      img.hidden = true;
      img.alt = `${ex.polarity} example`;
      const side = document.createElement("span");
      side.className = `pill ${ex.polarity === "no" ? "warn" : "ok"}`;
      side.textContent = ex.polarity === "no" ? "No" : "Yes";
      const other = ex.polarity === "no" ? "yes" : "no";
      const tools = document.createElement("span");
      tools.className = "example-tools";
      tools.append(
        button(`Make it ${other}`, () => run(() => change(noul, ex.id, other, out))),
        button("Delete", () => {
          if (confirm("Delete this example picture from the camera?")) run(() => change(noul, ex.id, null, out));
        }),
      );
      li.append(img, side, tools);
      thumbs.append(li);
      loadThumb(c, noul.name, ex.id, img);
    }

    const full = list.length >= MAX;
    const adds = document.createElement("div");
    adds.className = "noul-tools";
    const file = document.createElement("input");
    file.type = "file";
    file.accept = "image/jpeg,image/png";
    file.hidden = true;
    const pick = document.createElement("select");
    pick.setAttribute("aria-label", "Side for an uploaded picture");
    pick.innerHTML = '<option value="yes">as yes</option><option value="no">as no</option>';
    file.addEventListener("change", () => {
      const chosen = file.files && file.files[0];
      file.value = "";
      if (chosen) run(() => add(noul, pick.value, async () => chosen, out));
    });
    const addButtons = [
      button("Save live frame as yes", () => run(() => add(noul, "yes", liveFrame, out))),
      button("Save live frame as no", () => run(() => add(noul, "no", liveFrame, out))),
      button("Upload picture…", () => file.click()),
    ];
    for (const b of [...addButtons, pick]) {
      b.dataset.full = full ? "1" : "";
      b.disabled = full;
    }
    const note = document.createElement("span");
    note.className = "muted";
    note.textContent = full ? "Full: delete one to add another." : "";
    if (!full) masking(c).then((text) => { note.textContent = text; });
    adds.append(...addButtons, pick, file, note);

    wrap.append(head, thumbs, adds, out);
    return wrap;
  }

  // What happens to faces in a new example, from the camera's own setting.
  // Asked once per page turn, not once per noul.
  let maskAsk = { turn: -1, answer: null };
  function masking(c) {
    if (maskAsk.turn !== c.turn()) {
      maskAsk = { turn: c.turn(), answer: (async () => {
        try {
          const resp = await fetch(`${c.base()}/privacy`, { headers: HEADERS, cache: "no-store" });
          return maskNote(resp.ok ? await resp.json() : null);
        } catch {
          return maskNote(null);
        }
      })() };
    }
    return maskAsk.answer;
  }

  function maskNote(privacy) {
    const mode = privacy && privacy.face_mask;
    if (mode === "off") return "Face masking is off on this camera: faces stay in example pictures.";
    if (mode) return "The camera masks faces before it stores a picture.";
    return "";
  }

  async function loadThumb(c, name, id, img) {
    let resp;
    try {
      resp = await fetch(`${c.base()}/nouls/${encodeURIComponent(name)}/examples/${encodeURIComponent(id)}`,
        { headers: HEADERS, cache: "no-store" });
    } catch {
      return;
    }
    if (!resp.ok) return;  // missing on the card: the side pill still shows
    const url = URL.createObjectURL(await resp.blob());
    try {
      await Picture.show(img, url);
    } catch { /* unreadable: the side pill still shows */ }
    URL.revokeObjectURL(url);  // the picture is decoded; the page keeps no copy
  }

  return { box, fit, newId, withExample, maskNote, MAX, LIMIT };
})();
