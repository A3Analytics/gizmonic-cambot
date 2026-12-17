// Connect an AI app to the camera's /mcp endpoint (requirement C-6).
//
// The companion asks the camera for a token made only for that app, shows it
// once inside ready-made settings, and keeps no copy: it lives in this file's
// `made` until the dialog closes. Uses $ and api() from app.js.
"use strict";

const Connect = (() => {
  const REMOTE = "mcp-remote@0.18.3"; // pinned: it handles the token
  const json = (value) => JSON.stringify(value, null, 2);

  // What to paste, and where, for each app. made: {id, url, token}.
  const APPS = {
    "claude-code": {
      name: "Claude Code",
      before: "You need Claude Code on this computer.",
      steps: ["Paste this command into a terminal and press Return.", "Start Claude Code, or restart it if it is open."],
      config: ({ id, url, token }) =>
        `claude mcp add --transport http --scope user ${id} ${url} --header "Authorization: Bearer ${token}"`,
    },
    cursor: {
      name: "Cursor",
      before: "You need Cursor on this computer.",
      steps: ["Open the file .cursor/mcp.json in your home folder, or create it.",
        "Paste this in. If the file already lists servers, add only the camera's entry to them.", "Restart Cursor."],
      config: ({ id, url, token }) => json({ mcpServers: { [id]: { url, headers: { Authorization: `Bearer ${token}` } } } }),
    },
    "claude-desktop": {
      name: "Claude Desktop",
      before: "Claude Desktop reaches a camera on your network through a small helper, mcp-remote. It needs Node.js 18 or newer on this computer.",
      steps: ["In Claude Desktop, open Settings, then Developer, and click Edit Config.",
        "Paste this into the file it shows. If the file already lists servers, add only the camera's entry to them.", "Quit Claude Desktop and open it again."],
      // No space inside an argument: on Windows the app does not quote them.
      config: ({ id, url, token }) => json({ mcpServers: { [id]: {
        command: "npx",
        args: ["-y", REMOTE, url, "--header", "Authorization:${CAMBOT_AUTH}", "--allow-http", "--no-oauth"],
        env: { CAMBOT_AUTH: `Bearer ${token}` },
      } } }),
    },
    other: {
      name: "Another app",
      before: "It must support MCP servers over HTTP with a custom header, and run on a computer on the camera's network.",
      steps: ["Give the app this address and header."],
      config: ({ url, token }) => `URL:    ${url}\nHeader: Authorization: Bearer ${token}`,
    },
  };

  let camera = null;
  let made = null;

  const app = () => APPS[$("connect-app").value];

  function draw() {
    const { name, before, steps, config } = app();
    $("connect-before").textContent = before;
    $("connect-form").hidden = Boolean(made);
    $("connect-done").hidden = !made;
    $("connected").hidden = Boolean(made);
    if (!made) {
      if (!$("connect-name").dataset.typed) $("connect-name").value = name === "Another app" ? "" : name;
      return;
    }
    $("connect-steps").replaceChildren(...steps.map((step) => {
      const li = document.createElement("li");
      li.textContent = step;
      return li;
    }));
    $("connect-config").textContent = config(made);
    $("connect-copy").textContent = "Copy";
    $("connect-address").hidden = made.stable;
  }

  function open(cam) {
    camera = cam;
    made = null;
    $("connect-title").textContent = `Connect an AI app to ${cam.name}`;
    $("connect-name").dataset.typed = "";
    $("connect-password").value = "";
    $("connect-error").hidden = true;
    draw();
    $("connect-dialog").showModal();
    $("connect-app").focus();
    loadConnected(cam);
  }

  // ---- what already has access (X-1) ------------------------------------

  function note(text) {
    const li = document.createElement("li");
    li.className = "note";
    li.textContent = text;
    $("connected-list").replaceChildren(li);
  }

  const tokensUrl = (cam) => `/api/cameras/${encodeURIComponent(cam.id)}/tokens`;

  async function loadConnected(cam) {
    $("connected-error").hidden = true;
    note("Asking the camera…");
    try {
      const { tokens } = await api(tokensUrl(cam), { cache: "no-store" });
      if (camera === cam) $("connected-list").replaceChildren(...tokens.map((token) => row(cam, token)));
    } catch (err) {
      if (camera === cam) note(err.message);
    }
  }

  function row(cam, { id, name, created, current }) {
    const li = document.createElement("li");
    li.className = "connected-item";
    const text = document.createElement("span");
    text.textContent = name;
    const when = document.createElement("small");
    const date = created ? `Added ${new Date(created * 1000).toLocaleDateString()}` : "Date not known";
    when.textContent = current ? `${date} · This computer` : date;
    text.append(when);
    li.append(text);
    if (!current) {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "btn btn-small";
      button.textContent = "Remove";
      button.setAttribute("aria-label", `Remove ${name}`);
      button.addEventListener("click", () => remove(cam, id, name, button));
      li.append(button);
    }
    return li;
  }

  async function remove(cam, id, name, button) {
    if (!confirm(`Remove "${name}"? It loses access to ${cam.name} until it is connected again.`)) return;
    button.disabled = true;
    try {
      await api(`${tokensUrl(cam)}/${id}`, { method: "DELETE" });
      if (camera === cam) await loadConnected(cam);
    } catch (err) {
      button.disabled = false;
      $("connected-error").textContent = err.message;
      $("connected-error").hidden = false;
    }
  }

  async function submit(event) {
    event.preventDefault();
    const button = $("connect-submit");
    const error = $("connect-error");
    const cam = camera;
    error.hidden = true;
    button.disabled = true;
    button.textContent = "Connecting…";
    try {
      const data = await api(`/api/cameras/${encodeURIComponent(cam.id)}/mcp-token`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ password: $("connect-password").value, name: $("connect-name").value }),
      });
      $("connect-password").value = "";
      if (!$("connect-dialog").open || camera !== cam) return; // closed meanwhile
      made = data;
      draw();
      $("connect-copy").focus();
    } catch (err) {
      error.textContent = err.message;
      error.hidden = false;
    } finally {
      button.disabled = false;
      button.textContent = "Create token";
    }
  }

  async function copy() {
    try {
      await navigator.clipboard.writeText($("connect-config").textContent);
      $("connect-copy").textContent = "Copied";
    } catch {
      getSelection().selectAllChildren($("connect-config"));
      $("connect-copy").textContent = "Selected: press Ctrl+C or ⌘C";
    }
  }

  function forget() {
    made = null;
    camera = null;
    $("connect-password").value = "";
    $("connect-config").textContent = "";
    $("connected-list").replaceChildren();
  }

  function init() {
    $("connect-app").replaceChildren(...Object.entries(APPS).map(([value, { name }]) => {
      const option = document.createElement("option");
      option.value = value;
      option.textContent = name;
      return option;
    }));
    $("connect-app").addEventListener("change", draw);
    $("connect-name").addEventListener("input", (e) => { e.target.dataset.typed = "1"; });
    $("connect-form").addEventListener("submit", submit);
    $("connect-copy").addEventListener("click", copy);
    $("connect-cancel").addEventListener("click", () => $("connect-dialog").close());
    $("connect-close").addEventListener("click", () => $("connect-dialog").close());
    $("connect-dialog").addEventListener("close", forget);
  }

  return { init, open, APPS };
})();
