"use strict";

// An <img> that is on the page only while it shows a loaded picture, so the
// browser never draws its broken-image icon or the alt text in its place.
// Every <img> that takes camera pictures goes through here.
const Picture = (() => {
  const turns = new WeakMap(); // img -> number; a newer call wins over older ones
  const waiting = new WeakMap(); // img -> tells the call in progress it lost
  const next = (img) => {
    const turn = (turns.get(img) || 0) + 1;
    turns.set(img, turn);
    const lose = waiting.get(img);
    waiting.delete(img);
    if (lose) lose();
    return turn;
  };

  // Hide it and drop the picture. Also closes a clip stream.
  function clear(img) {
    next(img);
    img.onload = null;
    img.onerror = null;
    img.hidden = true;
    img.removeAttribute("src");
  }

  // Hide the old picture, load url, and show it once its first frame is in.
  // Resolves true when shown, false when a newer call took over; rejects when
  // it cannot be loaded. onLost: a shown stream broke later; it is hidden again.
  function show(img, url, onLost = null) {
    clear(img);
    const turn = turns.get(img);
    return new Promise((resolve, reject) => {
      let shown = false;
      waiting.set(img, () => resolve(false));
      img.onload = () => {
        if (turns.get(img) !== turn) return;
        shown = true;
        img.hidden = false;
        resolve(true);
      };
      img.onerror = () => {
        if (turns.get(img) !== turn) return;
        if (!shown) reject(new Error("The picture could not be shown."));
        clear(img);
        if (shown && onLost) onLost();
      };
      img.src = url;
    });
  }

  // Keep the old picture up until url has loaded, then swap (the live view).
  // Same results as show(); a bad picture leaves the old one in place.
  function swap(img, url) {
    const turn = next(img);
    return new Promise((resolve, reject) => {
      const probe = new Image();
      waiting.set(img, () => resolve(false));
      probe.onload = () => {
        if (turns.get(img) !== turn) return;
        img.src = url;
        img.hidden = false;
        resolve(true);
      };
      probe.onerror = () => {
        if (turns.get(img) === turn) reject(new Error("The camera sent a picture that could not be read."));
      };
      probe.src = url;
    });
  }

  return { clear, show, swap };
})();
