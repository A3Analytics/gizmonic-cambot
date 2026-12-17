"use strict";

// Plays a recorded range. It loads the range from the companion in pieces of
// 20 seconds, one at a time, so playing starts long before the whole range is
// here and the camera is free between pieces.
//
// The camera sends a piece as JPEGs back to back, without their times, so the
// pictures of a piece are spread evenly over it: a time is an estimate, at
// most a few seconds off.
const ClipPlayer = (() => {
  const PIECE_S = 20;
  const TICK_MS = 50;
  const REPORT_MS = 250;   // how often the position is reported between pictures
  const GAP_S = 2;         // nothing recorded for longer than this is jumped over
  const BUSY_MS = 1000;
  const BUSY_TRIES = 60;

  // Cut complete JPEGs off the front of buf. A picture ends at an end marker
  // (FF D9) followed by the next start marker (FF D8), or at the end of the
  // data. Inside picture data FF is always followed by 00, so FF D9 is only
  // ever the marker in the camera's baseline JPEGs.
  function split(buf, last) {
    const out = [];
    let start = 0;
    for (let i = 0; i + 3 < buf.length; i++) {
      if (buf[i] === 0xff && buf[i + 1] === 0xd9 && buf[i + 2] === 0xff && buf[i + 3] === 0xd8) {
        out.push(buf.slice(start, i + 2));
        start = i + 2;
      }
    }
    const n = buf.length;
    if (last && n - start > 4 && buf[n - 2] === 0xff && buf[n - 1] === 0xd9) {
      out.push(buf.slice(start));
      start = n;
    }
    return { pictures: out, rest: buf.slice(start) };
  }

  function join(a, b) {
    const out = new Uint8Array(a.length + b.length);
    out.set(a);
    out.set(b, a.length);
    return out;
  }

  // One range of one camera. changed() is called when anything below changes.
  function open(cameraId, from, to, changed) {
    const abort = new AbortController();
    const clip = {
      from, to,
      at: from,          // position, Unix seconds
      loaded: from,      // loaded up to here, the piece in progress included
      picture: null,     // {t, blob} at the position
      playing: false,
      waiting: false,    // playing, but the next piece is not here yet
      loading: false,
      ended: false,
      error: "",
      play, pause, close, fetchAll, file,
    };
    const pics = [];     // {t, blob}, in order
    let done = from;     // complete pieces reach up to here
    let ready = from;    // there are pictures up to here
    let pieceFrom = 0;   // index in pics of the piece in progress
    let pieceSince = 0;  // when it was asked for
    let index = -1;
    let timer = 0;
    let last = 0;
    let reported = 0;
    let closed = false;
    const tell = () => { if (!closed) { reported = performance.now(); changed(); } };

    async function request(a, b) {
      for (let tries = 1; ; tries++) {
        let resp;
        try {
          resp = await fetch(`/api/cameras/${encodeURIComponent(cameraId)}/clip?from=${a}&to=${b}`,
            { headers: HEADERS, cache: "no-store", signal: abort.signal });
        } catch {
          throw new Error("Could not reach the companion.");
        }
        if (resp.ok || resp.status === 404) return resp;
        let data = {};
        try { data = await resp.json(); } catch { /* not JSON */ }
        // The camera may still be finishing the last picture or clip.
        if (resp.status !== 409 || tries >= BUSY_TRIES || closed) {
          throw new Error(data.error || `The camera answered HTTP ${resp.status}.`);
        }
        await new Promise((done) => setTimeout(done, BUSY_MS));
      }
    }

    async function piece(a, b) {
      const resp = await request(a, b);
      if (resp.status === 404) {
        let data = {};
        try { data = await resp.json(); } catch { /* not JSON */ }
        if (data.code === "no_frames") return;  // a gap in the recording
        throw new Error(data.error || "The camera has no pictures in that range.");
      }
      const expected = Number(resp.headers.get("X-Cambot-Frames")) || 0;
      const reader = resp.body.getReader();
      const length = b - a;
      let found = 0;
      let rest = new Uint8Array(0);
      for (;;) {
        let step;
        try {
          step = await reader.read();
        } catch {
          throw new Error("The camera stopped sending the clip.");
        }
        const cut = split(step.done ? rest : join(rest, step.value), step.done);
        rest = cut.rest;
        for (const jpeg of cut.pictures) {
          // By the expected number until the real one is known.
          const t = a + length * Math.min(0.98, found / (expected || Infinity));
          pics.push({ t, blob: new Blob([jpeg], { type: "image/jpeg" }) });
          found += 1;
        }
        if (step.done) break;
        if (expected && cut.pictures.length) {
          ready = clip.loaded = a + length * Math.min(0.98, found / expected);
          tell();
        }
      }
      for (let i = 0; i < found; i++) pics[pieceFrom + i].t = a + (length * i) / found;
    }

    async function load() {
      clip.loading = true;
      clip.error = "";
      try {
        while (done < to && !closed) {
          const end = Math.min(done + PIECE_S, to);
          pieceFrom = pics.length;
          pieceSince = performance.now();
          await piece(done, end);
          if (closed) return;
          done = ready = clip.loaded = end;
          tell();
        }
        if (!pics.length) throw new Error("The camera has no pictures in that range.");
      } catch (err) {
        if (closed) return;
        // Half a piece is dropped: it is asked for again as a whole.
        clip.error = err.message;
        pics.length = pieceFrom;
        index = Math.min(index, pics.length - 1);
        ready = clip.loaded = done;
        clip.at = Math.min(clip.at, done);
      } finally {
        clip.loading = false;
      }
      tell();
    }

    // After a wait, go on once the rest of the piece should arrive before the
    // pictures that are here run out.
    function enough(now) {
      if (done > clip.at) return true;
      const start = done;
      const end = Math.min(start + PIECE_S, to);
      const perSecond = (now - pieceSince) / 1000 / (ready - start);
      return ready > clip.at && (end - ready) * perSecond <= ready - clip.at;
    }

    function tick() {
      const now = performance.now();
      const before = `${index} ${clip.waiting}`;
      if (clip.waiting && enough(now)) clip.waiting = false;
      else if (!clip.waiting) clip.at = Math.min(clip.at + (now - last) / 1000, ready);
      last = now;
      while (index + 1 < pics.length && pics[index + 1].t <= clip.at) index += 1;
      // Jump over a stretch without pictures once the last one has been seen.
      const next = index + 1 < pics.length ? pics[index + 1].t : ready;
      const since = index < 0 ? Infinity : clip.at - pics[index].t;
      if (next - clip.at > GAP_S && since >= GAP_S) {
        clip.at = next;
        if (index + 1 < pics.length) index += 1;
      }
      clip.picture = pics[index] || null;
      clip.ended = clip.at >= to;
      clip.waiting = !clip.ended && (clip.waiting || clip.at >= ready);
      if (clip.ended || (clip.waiting && clip.error)) halt();
      if (!clip.playing || before !== `${index} ${clip.waiting}` || now - reported >= REPORT_MS) tell();
    }

    function halt() {
      clip.playing = false;
      clip.waiting = false;
      clearInterval(timer);
    }

    // From the start again when it had ended; what is loaded is kept.
    function play() {
      if (closed || clip.playing) return;
      if (clip.ended) {
        clip.at = from;
        clip.ended = false;
        index = -1;
      }
      if (!clip.loading && done < to) load();
      clip.playing = true;
      clip.waiting = clip.at >= ready;
      last = performance.now();
      timer = setInterval(tick, TICK_MS);
      tell();
    }

    // Load the rest of the range, playing or not.
    function fetchAll() {
      if (!closed && !clip.loading && (done < to || !pics.length)) load();
    }

    // The whole range as one file, JPEGs back to back; null until it is here.
    function file() {
      if (done < to || !pics.length) return null;
      return new Blob(pics.map((p) => p.blob), { type: "video/x-motion-jpeg" });
    }

    // Loading goes on.
    function pause() {
      if (!clip.playing) return;
      halt();
      tell();
    }

    // Stops loading, which frees the camera, and drops the pictures.
    function close() {
      closed = true;
      halt();
      abort.abort();
      pics.length = 0;
    }

    return clip;
  }

  return { open, split };
})();
