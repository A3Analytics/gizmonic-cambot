// The settings shown for each AI app (C-6). Run by test_static_js.py with node.
"use strict";

const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const file = path.join(__dirname, "../../companion/src/cambot/static/connect.js");
const APPS = vm.runInNewContext(`${fs.readFileSync(file, "utf8")}\nConnect.APPS`, {});
const made = { id: "cambot-ab12", url: "http://cambot-ab12.local/mcp", token: "cbt_0123" };
const config = (app) => APPS[app].config(made);

assert.equal(config("claude-code"),
  'claude mcp add --transport http --scope user cambot-ab12 http://cambot-ab12.local/mcp --header "Authorization: Bearer cbt_0123"');

assert.deepEqual(JSON.parse(config("cursor")),
  { mcpServers: { "cambot-ab12": { url: made.url, headers: { Authorization: "Bearer cbt_0123" } } } });

const desktop = JSON.parse(config("claude-desktop")).mcpServers["cambot-ab12"];
assert.equal(desktop.command, "npx");
assert.ok(desktop.args.every((arg) => !arg.includes(" ")), "Claude Desktop on Windows splits arguments at spaces");
assert.ok(desktop.args.every((arg) => !arg.includes(made.token)), "the token stays out of the process list");
assert.match(desktop.args[1], /^mcp-remote@\d+\.\d+\.\d+$/);
assert.equal(desktop.env.CAMBOT_AUTH, "Bearer cbt_0123");

assert.ok(config("other").includes(made.url) && config("other").includes("Bearer cbt_0123"));
