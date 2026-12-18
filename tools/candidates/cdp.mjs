// Drives headless Chromium over the DevTools protocol: opens a page, waits, evaluates, and takes pictures.
// Usage: node cdp.mjs <out folder> '<steps as JSON>', with BASE the page's origin and CHROME the browser.
import { spawn } from "node:child_process";
import fs from "node:fs";
const OUT = process.argv[2];
const BASE = process.env.BASE || "http://127.0.0.1:7290";
const PORT = 9333;
const chrome = spawn(process.env.CHROME || "chromium",
  ["--headless=new", `--remote-debugging-port=${PORT}`, "--user-data-dir=/tmp/chrome-profile", "--no-first-run", "--no-sandbox",
   "--hide-scrollbars", "--use-gl=swiftshader", "--enable-unsafe-swiftshader", "about:blank"], { stdio: "ignore" });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let ws, id = 0; const waiting = new Map(); const logs = [];
async function connect() {
  for (let i = 0; i < 100; i++) { try { const list = await (await fetch(`http://127.0.0.1:${PORT}/json`)).json(); const page = list.find((t) => t.type === "page"); if (page) return page.webSocketDebuggerUrl; } catch {} await sleep(200); }
  throw new Error("no chrome");
}
function send(method, params = {}) { const n = ++id; ws.send(JSON.stringify({ id: n, method, params })); return new Promise((res, rej) => waiting.set(n, { res, rej })); }
async function evaluate(expr) { const r = await send("Runtime.evaluate", { expression: expr, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 400)); return r.result.value; }
async function open(path, width, height) {
  await send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false });
  await send("Page.navigate", { url: BASE + path });
  for (let i = 0; i < 60; i++) { await sleep(150); if (await evaluate("document.readyState") === "complete") break; }
}
async function waitFor(expr, ms = 15000) { const end = Date.now() + ms; while (Date.now() < end) { if (await evaluate(expr)) return true; await sleep(150); } return false; }
async function shot(name) {
  const { data } = await send("Page.captureScreenshot", { format: "png" });
  fs.writeFileSync(`${OUT}/${name}.png`, Buffer.from(data, "base64"));
}
const steps = JSON.parse(process.argv[3]);
ws = new WebSocket(await connect());
await new Promise((r) => ws.addEventListener("open", r));
ws.addEventListener("message", (event) => {
  const msg = JSON.parse(event.data);
  if (msg.id && waiting.has(msg.id)) { const w = waiting.get(msg.id); waiting.delete(msg.id); msg.error ? w.rej(new Error(msg.error.message)) : w.res(msg.result); }
  else if (msg.method === "Runtime.exceptionThrown") logs.push("EXCEPTION " + JSON.stringify(msg.params.exceptionDetails).slice(0, 500));
  else if (msg.method === "Runtime.consoleAPICalled" && ["error", "warning"].includes(msg.params.type)) logs.push("CONSOLE " + msg.params.args.map((a) => a.value || a.description).join(" "));
  else if (msg.method === "Log.entryAdded" && msg.params.entry.level === "error") logs.push("LOG " + msg.params.entry.text + " " + (msg.params.entry.url || ""));
});
await send("Page.enable"); await send("Runtime.enable"); await send("Log.enable");
try {
  for (const step of steps) {
    if (step.open) await open(step.open, step.width, step.height);
    if (step.eval) console.log(step.label || "eval", JSON.stringify(await evaluate(step.eval)));
    if (step.wait) console.log("wait", step.wait.slice(0, 60), await waitFor(step.wait, step.ms));
    if (step.shot) { await shot(step.shot); console.log("shot", step.shot); }
  }
} finally {
  console.log(logs.length ? logs.join("\n") : "no console errors");
  ws.close(); chrome.kill();
}
