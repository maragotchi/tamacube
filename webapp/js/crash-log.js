// The crash log page (#crash-log, no tab: people are sent there by a link). Reads /crashlog.txt, which the firmware writes at the start after a
// crash (crash_log.h), and shows it. Nothing leaves the page by itself: "Send on GitHub" opens a filled-in report the person posts themself.
import { page, cardEntries } from "./files.js";

const $ = (id) => document.getElementById(id);
const PATH = "/crashlog.txt";
const REPORT = "https://github.com/maragotchi/tamacube/issues/new";
const SENT = 3;   // the newest ones: an address has room for no more
let text = "", waiting = false;

function say(what, error = false) {
  $("crash-message").textContent = what;
  $("crash-message").className = error ? "error" : "";
}

function show(found) {
  text = found;
  $("crash-text").textContent = found;
  $("crash-found").hidden = !found;
}

async function read() {
  if ($("panel-crashes").hidden || !page.board) return;
  waiting = page.busy || page.linking;
  if (waiting) return;
  if (!cardEntries().some((entry) => entry.path.toLowerCase() === PATH)) {
    show("");
    say("There is no crash log on this device.");
    return;
  }
  say("Reading the log...");
  page.setBusy(true);
  try {
    show(new TextDecoder().decode(await page.board.download(PATH)).trim());
    say("");
  } catch (error) {
    show("");
    say(error.message || String(error), true);
  }
  page.setBusy(false);
}

$("crash-send").addEventListener("click", () => {
  const newest = text.split(/\n\n+/).slice(0, SENT).join("\n\n");
  const about = "What were you doing when it crashed?\n\n\n\nCrash log:\n```\n" + newest + "\n```\n";
  window.open(REPORT + "?" + new URLSearchParams({ title: "Crash: " + ((newest.match(/^Error: (.*)$/m) || [])[1] || "").slice(0, 80), body: about }), "_blank", "noopener");
});
$("crash-copy").addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(text);
    say("Copied.");
  } catch {
    say("Your browser did not allow copying. Use Save file.", true);
  }
});
$("crash-save").addEventListener("click", () => {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([text], { type: "text/plain" }));
  a.download = "crashlog.txt";
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 10000);
});
window.addEventListener("tamacube:state", () => { if (waiting && !page.busy && !page.linking) setTimeout(() => { if (waiting) read(); }); });
window.addEventListener("tamacube:listing", read);
window.addEventListener("tamacube:tab", (event) => { if (event.detail === "crash-log") read(); });
window.addEventListener("tamacube:disconnected", () => { waiting = false; show(""); say(""); });
if (!$("panel-crashes").hidden) read();
