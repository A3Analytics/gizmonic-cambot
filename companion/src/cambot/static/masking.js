"use strict";

// The Face masking switch on the camera's Live page (requirement F-7). The
// camera applies a change at once and keeps it. Turning masking off asks
// first; turning it on does not.
const Masking = (() => {
  let shown = null;  // the camera the switch stands for
  let turn = 0;      // goes up with each camera shown or change made; an older answer is dropped

  const url = (cam) => `${cameraBase(cam.id)}/api/v1/privacy`;

  function set(on) {
    const known = typeof on === "boolean";
    $("mask-toggle").checked = known && on;
    $("mask-toggle").disabled = !known;
  }

  function note(text) {
    $("mask-error").textContent = text;
    $("mask-error").hidden = !text;
  }

  const state = (data) => (data && (data.face_mask === "on" || data.face_mask === "off") ? data.face_mask === "on" : null);

  async function read(cam) {
    return state(await api(url(cam), { cache: "no-store" }));
  }

  // Off-limits until the camera has said which way it is set.
  async function show(cam) {
    const mine = ++turn;
    shown = cam;
    set(null);
    note("");
    try {
      const on = await read(cam);
      if (mine === turn) set(on);
    } catch { /* offline, or firmware without the setting; it stays off-limits */ }
  }

  async function change() {
    const cam = shown;
    const on = $("mask-toggle").checked;
    if (!on && !confirm(`Turn off face masking on ${cam.name}?\n\n`
      + "Faces will no longer be hidden in its live view, recorded pictures, video and downloads, "
      + "or in pictures it sends to AI model providers. This applies to everyone who uses this camera, "
      + "until it is turned on again.")) {
      $("mask-toggle").checked = true;
      return;
    }
    const mine = ++turn;
    $("mask-toggle").disabled = true;
    note("");
    let now = null;
    let failed = "";
    try {
      now = state(await api(url(cam), {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ face_mask: on ? "on" : "off" }),
      }));
    } catch (err) {
      failed = err.message;
      // It may have been applied all the same: show what the camera says, not a guess.
      try { now = await read(cam); } catch { /* not known */ }
    }
    if (mine !== turn) return;
    set(now);
    if (now === on) return;
    note(now === null ? `It is not known whether face masking is on: ${failed || "the camera did not say."}`
      : `Face masking is still ${now ? "on" : "off"}: ${failed || "the camera did not change it."}`);
  }

  function init() {
    $("mask-toggle").addEventListener("change", change);
  }

  return { init, show };
})();
