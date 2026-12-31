// The Mods tab: one toggle for each mod, on: installed on the device, off: removed. The mods are part of its firmware (board_mods.h), so
// installing one is a single switch: it is done at once, the device keeps it, and every app on it knows it, whatever is being played. A mod is
// used on the device, never from here. The device's own menu has the same switches (Settings > Mods), so the page asks which are on when the
// tab is opened and when another game was started; nothing is asked while the tab is closed.
import { page } from "./files.js";

const $ = (id) => document.getElementById(id);
const here = () => !$("panel-mods").hidden;
const TOGGLES = { pet: { box: $("mod-pet"), state: $("mod-pet-state"), digit: "1" }, ezgotchi: { box: $("mod-ezgotchi"), state: $("mod-ezgotchi-state"), digit: "2" }, replay: { box: $("mod-replay"), state: $("mod-replay-state"), digit: "3" } };

let mods = null;     // which are installed, as the device said last (board.js mods); null: nothing yet
let none = false;    // its firmware has no mods
let failed = null;   // the one it did not answer for
let waiting = false; // the tab was opened while the device was busy: ask as soon as it is free

// The mod that was switched last, and what its tile says about it: the same words for the firmware's own two and for the others (card-mods.js).
export const switched = { mod: "", text: "" };
export function tellSwitched(mod = "", on = false, done = false) {
  Object.assign(switched, { mod, text: !mod ? "" : done ? (on ? "Installed." : "Switched off.") : on ? "Installing..." : "Switching off..." });
}
export const noMods = () => none;   // for card-mods.js: a firmware from before the mods

function say(text) {
  $("mods-message").textContent = text;
  $("mods-message").className = text ? "error" : "";
}

// Asks which mods are installed. With a name: after the device was told to switch that one to where its toggle stands.
async function ask(name = null) {
  if (!page.board) return;
  if (page.busy || page.linking) {
    waiting = !name;
    return;
  }
  waiting = false;
  const box = name && TOGGLES[name].box, focused = document.activeElement === box;
  failed = null;
  say("");
  if (name) tellSwitched(name, box.checked);
  page.setBusy(true);
  try {
    const command = name ? TOGGLES[name].digit + (box.checked ? "1" : "0") : "";
    const said = await page.board.mods(command) || (mods ? null : await page.board.mods());   // (asked twice before it counts as a firmware without them)
    none = !said && !mods;
    mods = said || mods;
    if (!said) failed = name;
    else if (name) tellSwitched(name, mods[name], true);
  } catch (error) {
    failed = name;
    if (!name && page.board) say(error.message || String(error));
  }
  page.setBusy(false);
  if (focused) box.focus();   // (it was out of use meanwhile, which takes the keyboard off it)
}

function stateOf(name) {
  if (failed === name) return "The device did not answer. Try again.";
  return switched.mod === name ? switched.text : "";
}

function show() {
  const known = !!page.board && !!mods;
  const connection = document.querySelector("#panel-mods .connection-status");
  if (connection.textContent === "Not connected.") connection.textContent = "";   // (the button says it)
  $("mods-hint").textContent = none ? "Update Tamacube on the Home tab to use mods." : "";
  for (const [name, { box, state }] of Object.entries(TOGGLES)) {
    if (!page.busy) box.checked = known && !!mods[name];   // (busy: it stays where it was put, until the device has answered)
    const missing = known && mods[name] === undefined;   // a firmware from before this mod
    box.disabled = !known || missing || page.busy || page.linking;
    const text = missing ? "Update Tamacube on the Home tab to get this one." : known ? stateOf(name) : "";
    if (state.textContent !== text) state.textContent = text;   // (a screen reader reads it out each time it is set)
    state.className = known && failed === name ? "error" : "";
  }
}

for (const [name, { box }] of Object.entries(TOGGLES)) box.addEventListener("change", () => ask(name));
window.addEventListener("tamacube:state", () => {   // connected, busy, free again
  show();
  if (waiting && here() && !page.busy && !page.linking) setTimeout(() => { if (waiting && here()) ask(); });   // (once all have heard that it is free)
});
window.addEventListener("tamacube:listing", () => { if (here()) ask(); });
window.addEventListener("tamacube:tab", (event) => { if (event.detail === "mods") ask(); });
window.addEventListener("tamacube:disconnected", () => { mods = null; none = false; failed = null; waiting = false; tellSwitched(); say(""); });
show();
