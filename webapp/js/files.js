// "Add your games": connects to the board over USB (Web Serial) and shows every game file on its card: each .bin in the card's top folder,
// in /roms and in the folders of /roms, with what the board says it is. A new game goes into its family's folder of /roms. The board's side
// is serial J, l, m, E, F and f (docs/SERIAL.md).
import { dlcKind } from "./dlc-files.js";
import { SerialLink } from "./serial-link.js";
import { Board, compareFirmware } from "./board.js";
import { loadConfig, loadSource, fetchManifest } from "./updates.js";
import { DEVICES, DEFAULT_DEVICE, deviceOf } from "./devices.js";
import { crc32, hex32 } from "./checksums.js";
import { pathFits, nameRoom } from "./rom-names.js";
import { NO_SERIAL, noSerial, pickPort } from "./usb-port.js";
export { NO_SERIAL, noSerial, viaUsb, pickPort, portAgain } from "./usb-port.js";

const $ = (id) => document.getElementById(id);
const params = new URLSearchParams(location.search);
const state = { meetsKind: new Map(), link: null, board: null, entries: [], roms: [], nowPath: "", nowName: "", busy: false, linking: false, showGames: true };

// What a game goes with: its saved game beside it (the Tama-Go, the Friends and the classics keep it in .sav and .sav2, and the board keeps
// older ones as .old) and its picture.
const COMPANION_ENDINGS = [".sav", ".sav2", ".sav.old", ".sav2.old", ".sav.old2", ".sav2.old2", ".prv"];

// The multiplayer (multiplayer.js) is told about the connection through events, and says when a link is running.
const tell = (name, detail) => window.dispatchEvent(new CustomEvent("tamacube:" + name, { detail }));
window.addEventListener("tamacube:linkstate", (event) => { state.linking = !!event.detail; render(); });
const locked = () => state.busy || state.linking || noSerial;

// A browser that cannot reach the device (usb-port.js): the banner says so and every button is off. The tabs still turn, so the page can be read.
$("browser-banner").textContent = NO_SERIAL;
$("browser-banner").hidden = !noSerial;
// (Not `inert`: that also takes the page's words away from a screen reader. The buttons and fields are off, which greys them; the words stay.)
if (noSerial) {
  const main = document.querySelector("main");
  main.classList.add("no-serial");
  main.querySelectorAll("button, input").forEach((control) => { control.disabled = !control.closest("#panel-make-mod, .mod-open"); });   // (these need no device)
  main.querySelectorAll("summary").forEach((summary) => {
    summary.setAttribute("aria-disabled", "true");
    summary.tabIndex = -1;
    summary.addEventListener("click", (event) => event.preventDefault());
  });
}

// For install.js.
export const page = {
  get link() { return state.link; },
  get board() { return state.board; },
  get busy() { return state.busy; },
  get linking() { return state.linking; },
  get playing() { return state.roms.find(isPlaying)?.device || ""; },   // what kind of game (devices.js, device.c)
  get playingFamily() { const rom = state.roms.find(isPlaying); return (rom && familyFolder(rom)) || ""; },   // "Meets", "ON" and "SOME" are one kind
  get fake() { return params.has("fake"); },
  setBusy(on) { state.busy = on; render(); },
};
// For borders.js: what is on the card, read it again, and a job that keeps the other buttons off meanwhile.
export const cardEntries = () => state.entries;
export const refreshCard = () => refresh();
export const forgetEntry = (path) => { state.entries = state.entries.filter((entry) => entry.path !== path); };   // deleted: no need to read the card again
export const runJob = (text, job, where = "games") => work(text, job, where);
export const connectBoard = (where = "dialog") => connect(false, where);
export const disconnectBoard = () => disconnect();   // the browser's port chooser: call it straight from a click

// The connect row (Connect, Disconnect, how it stands) is on both tabs: one connection, shown in both places.
const each = (selector, job) => document.querySelectorAll(selector).forEach(job);
export function showConnection(text) {
  each(".connection-status", (span) => { span.textContent = text; });
}

// ---- where the page tells what it is doing: the section the action was started from ------------------------------------------------------
// "games" (step 2), "borders" (step 3's list), "dialog" (the border window), and a tab's own: "dlc", "shots", "mods", "multi", "crash" (no tab: tabs.js). Each has a plain bar ("Working...
// 42 %") and a message line; nothing shows anywhere else. The bar only moves forward: steps that know how far they are set it, and between
// them it creeps on towards 90 %, so it never stands still while the device works.
const MESSAGE_IDS = { games: "file-message", borders: "border-list-status", dialog: "border-status", gallery: "gallery-status", multi: "multi-message", dlc: "dlc-message", shots: "shots-message", mods: "mods-message", crash: "crash-message" };
let place = "games";
let barCeiling = 90;
// The connection's own steps use this much of the bar: all of it, or the first part when the multiplayer tab copies the game afterwards.
let connectSpan = 1;
function stepBar(fraction, upTo) {
  setProgress("", fraction === undefined ? undefined : fraction * connectSpan, upTo * connectSpan);
}
// What the multiplayer tab does once a connection made there has read the card (multiplayer.js: the game is copied, inside the same bar).
let afterConnect = null;
export function setAfterConnect(job) { afterConnect = job; }   // the creep stops below this: the step running now ends there (the next step moves it on)
let barValue = 0, creep = null, hideTimer = null, barRunning = false, barPlace = "games", barLabel = "Working";
// What the bar shows glides towards barValue (where the work is) at an even pace, every screen frame: a step that finishes never makes it
// jump (the owner: "nice and smooth", 26 November).
let shown = 0, frame = 0, ending = false, lastFrameMs = 0, atFull = null;   // atFull: resolves the promise endProgress gave
function drawBar(nowMs) {
  frame = 0;
  const bar = $("work-" + barPlace);
  if (!bar) return;
  const seconds = lastFrameMs ? Math.min(0.1, (nowMs - lastFrameMs) / 1000) : 0.016;
  lastFrameMs = nowMs;
  const gap = barValue - shown;
  if (gap > 0) shown += Math.min(gap, Math.max(1.5 * seconds, gap * 4 * seconds), (ending ? 70 : 30) * seconds);   // at most 30 % a second (70 at the end), on any screen
  bar.querySelector(".work-text").textContent = `${barLabel}... ${Math.floor(shown)}%`;
  bar.querySelector("progress").value = shown;
  if (ending && shown >= 99.9) {   // full: what was loaded shows now (atFull), the bar a moment later goes away
    ending = false;
    shown = 100;
    bar.querySelector(".work-text").textContent = `${barLabel}... 100%`;
    bar.querySelector("progress").value = 100;
    if (atFull) { atFull(); atFull = null; }
    hideTimer = setTimeout(() => { bar.hidden = true; }, 350);
    return;
  }
  if (barRunning || ending) frame = requestAnimationFrame(drawBar);
  else lastFrameMs = 0;
}
function showBar() {
  const bar = $("work-" + barPlace);
  if (!bar) return;
  bar.hidden = false;
  if (!frame) frame = requestAnimationFrame(drawBar);
}
// label: what the bar says it is doing ("Uploading"), from the job's own text without its dots.
function startProgress(where = place, label = "Working") {
  clearTimeout(hideTimer);
  document.querySelectorAll(".work").forEach((bar) => { bar.hidden = true; });
  barPlace = where;
  barRunning = true;
  barValue = 2;
  shown = 0;
  ending = false;
  lastFrameMs = 0;
  barCeiling = 90;
  clearInterval(creep);
  creep = null;
  barLabel = label.replace(/[.\s]+$/, "") || "Working";
  showBar();
  progressStep(barLabel);
}
// The page works on its own again (or does the next thing): the bar says so and creeps on.
// fraction: where the bar is now; upTo: how far it may creep while this step runs (both 0..1).
function progressStep(label, fraction, upTo) {
  if (!barRunning) return;
  barLabel = label;
  setProgress(label, fraction, upTo);
  if (!creep) creep = setInterval(() => { if (barValue < barCeiling) barValue += (barCeiling - barValue) * 0.012; showBar(); }, 50);
}
// A step that says how far it is and gives no upTo is measured (bytes sent, files done): the bar stands where the work is and does not
// creep ahead of it. Until 8 December it crept on towards 90 % during an upload, far ahead of the bytes (the owner: "one that's fake").
export function setProgress(text, fraction, upTo) {
  if (!barRunning) return;   // (the installer has its own bar)
  const measured = fraction !== undefined && fraction !== null;
  if (measured) barValue = Math.max(barValue, Math.min(99, fraction * 100));
  if (upTo !== undefined) barCeiling = Math.max(barValue, upTo * 100);
  else if (measured) barCeiling = barValue;
  showBar();
}
// What the bar says in front of its per cent ("Adding 3 of 12"), for a job that counts its files.
export function setBarLabel(label) {
  if (barRunning) barLabel = label;
}
// done: false when the job did not get there (not connected, an error): the bar stops and goes at once, the red message says why.
// Returns a promise that resolves when the bar has reached 100 % (at once when it stops): what was loaded is shown then.
function endProgress(done = true) {
  clearInterval(creep);
  creep = null;
  barRunning = false;
  if (!done) {
    cancelAnimationFrame(frame);
    frame = 0;
    ending = false;
    const bar = $("work-" + barPlace);
    if (bar) bar.hidden = true;
    return Promise.resolve();
  }
  barValue = 100;
  ending = true;   // it glides to 100 %, then goes (drawBar)
  const full = new Promise((resolve) => { atFull = resolve; });
  // A tab in the background gets no animation frames: the bar would never reach 100 % and the job would never end. Two seconds is plenty
  // for the glide on a visible page; after that it is over regardless (27 November).
  const waitingFor = atFull;
  setTimeout(() => {
    if (atFull !== waitingFor) return;
    ending = false;
    const bar = $("work-" + barPlace);
    if (bar) bar.hidden = true;
    atFull = null;
    waitingFor();
  }, 2000);
  showBar();
  if (!$("work-" + barPlace)) { atFull(); atFull = null; }   // (no bar to watch)
  return full;
}

// ---- small helpers ----------------------------------------------------------------------------------------------------------------

function say(text, kind = "") {
  const box = $(MESSAGE_IDS[place] || "file-message");
  box.textContent = text;
  box.className = kind;
  if (text && kind === "error") box.scrollIntoView({ block: "nearest" });   // (it stands above the games: someone far down the list sees it too)
}

function baseName(path) {
  return path.split("/").pop();
}

function parentOf(path) {
  const cut = path.lastIndexOf("/");
  return cut <= 0 ? "/" : path.slice(0, cut);
}

function join(folder, name) {
  return folder === "/" ? "/" + name : folder + "/" + name;
}

// A game file ends in ".bin", or in ".bin.sav": a tamaemu save, which is the game's whole flash with the saved game in it. The board
// runs it like a .bin and saves into it (TamaBoard board_games.h), and names it "<name>.sav" so it does not read like the .bin beside it.
const ROM_ENDING = /\.bin(\.sav)?$/i;
function romEnding(path) {
  const found = ROM_ENDING.exec(path);
  return found ? found[0] : "";
}
function withoutBin(path) {
  return path.replace(ROM_ENDING, (all, sav) => (sav ? ".sav" : ""));
}

function megabytes(bytes) {
  if (bytes < 1024) return bytes + " B";
  if (bytes < 1048576) return Math.max(1, Math.round(bytes / 1024)) + " KB";
  return (bytes / 1048576).toFixed(bytes >= 10485760 ? 0 : 1) + " MB";
}

// One job at a time: the board's serial line does one thing at once.
async function work(startText, job, where = "games") {
  if (locked()) return;
  place = where;
  state.busy = true;
  render();
  say("");
  startProgress(where, startText);
  let done = true;   // a job that gives up returns false
  try {
    done = (await job()) !== false;
  } catch (error) {
    done = false;
    const text = error && error.message ? error.message : String(error);
    say(text, "error");
    if (!state.board) showConnection("Not connected.");   // (why stands in the message line: once)
  } finally {
    await endProgress(done);   // the bar reaches 100 % first; then the games, the borders and the rest show (the owner, 26 November)
    state.busy = false;
    place = "games";
    render();
    if (state.pendingListing) {
      const listing = state.pendingListing;
      state.pendingListing = null;
      tell("listing", listing);
    }
  }
}

// The games of the other apps on the chip, by the names they load (firmware/smart romcache.cpp, TamaBoard board_games.cpp).
const onCard = (path) => state.entries.find((e) => e.type === "file" && e.path.toLowerCase() === path);
const appFile = (own) => onCard(own) || state.roms.find((rom) => rom.app === own);   // the one its app plays, wherever it lies
const appGame = (path) => APP_GAMES.find(([own]) => own === path)[1];
// The name each app looks for, the game, its kind, what the device calls it where it found the file under another name, and its save.
const APP_GAMES = [["/smart.bin", "Smart", "smart", "smart", "/smart.sav"], ["/pix_party.bin", "Pix Party", "pix", "pix-party", "/pix.sav"], ["/pix_v3.bin", "Pix", "pix", "pix", "/pix_v3.sav"]];
// The order of the list (the owner, 26 November): Classic, Tama-Go, Plus Color, iD L, P's, then Meets / On, Smart, Pix; each family by name.
const FAMILIES = [/^e0c6$/, /^tamago$/, /^friends$/, /^plus-color/, /^(idl|id)/, /^ps$/, /^4u/, /^meets$/, /^smart$/, /^pix$/];
function familyOrder(rom) {
  if (rom.own && !appFile(rom.own)) return -1;   // it waits for "Add to device": first
  if (!rom.game) return FAMILIES.length + 1;   // a file the board does not know as a game: after the games
  const i = FAMILIES.findIndex((re) => re.test(rom.device || ""));
  return i < 0 ? FAMILIES.length : i;
}

// Where the board looks for games: the card's top folder, /roms and the folders in it. (The Tama-Go's figures are .bin files too.)
function isGameFile(path) {
  const p = path.toLowerCase();
  if (!ROM_ENDING.test(p)) return false;
  return parentOf(p) === "/" || (p.startsWith("/roms/") && !p.startsWith("/roms/figures/"));
}

// The folders the board makes in /roms on a new card, one for each family (TamaBoard board_games.cpp ROM_FOLDERS), by the name the
// board gives a game. Its game list shows a game in /roms/iD L under "iD L", as it shows a loose iD L game.
const FOLDER_OF = { "iD L": "iD L", "iD L E": "iD L", "iD L 15th": "iD L", "Spacey": "iD L", "iD": "iD", "iD Melody": "iD", "4U": "4U", "4U+": "4U",
  "Plus Color": "Plus Color", "Hexagontchi": "Plus Color", "P's": "P's", "Classic": "Classic", "Tama-Go": "Tama-Go", "Friends": "Friends" };
// A Meets, an On and a Some are one kind of game to the board; which it is, is the word at 0x368 of the file (board_games.cpp MEETS_BUILDS).
const ON_BUILDS = new Set([0x001e41c4, 0x001e277c, 0x001df164]);
const SOME_BUILDS = new Set([0x001d7924, 0x001d9364]);
const MEETS_BUILD_OFFSET = 0x368;
function familyFolder(rom) {
  if (!rom.game) return null;
  if (rom.family) return rom.family;   // the board's own word (firmware of 30 November on); below: what an older one leaves to the page
  if (rom.game === "Meets") return rom.meetsKind || null;
  return FOLDER_OF[rom.game] || null;
}

// What the list calls a game. The device's own word for an ON or a SOME is "Meets", the hardware all three share; its menus call them ON and SOME.
function gameKind(rom) {
  return rom.game === "Meets" ? familyFolder(rom) || rom.game : rom.game;
}

// The same for the game file at this path; "" when the device doesn't know it (the Screenshots tab goes by it).
export function gameKindAt(path) {
  const rom = state.roms.find((one) => one.path === path);
  return (rom && rom.game && gameKind(rom)) || "";
}

// The folder of /roms a loose game belongs in, as the card spells it; null when it is in a folder already, is being played, is another
// app's game, or the card has no such folder (the owner's own folders are left as they are: nothing is made here).
function folderFor(rom) {
  const family = familyFolder(rom);
  const at = parentOf(rom.path).toLowerCase();
  if (!family || rom.app || isPlaying(rom) || (at !== "/" && at !== "/roms")) return null;
  const folder = state.entries.find((e) => e.type === "dir" && e.path.toLowerCase() === ("/roms/" + family).toLowerCase());
  return folder ? folder.path : null;
}

// ---- the card ---------------------------------------------------------------------------------------------------------------------

function tellListing(listing) {
  if (state.busy) state.pendingListing = listing;   // told once the bar is full (work)
  else tell("listing", listing);
}

async function refresh(afterPlacing = false) {
  let noCard = false, cardListed = true, cardUnreadable = false;
  try {
    stepBar(undefined, 0.75);
    state.entries = await state.board.listAll();
  } catch (error) {
    if (!state.board.waitingForRom) throw error;
    state.entries = [];   // a board with no game yet: without a card it has nothing to list
    noCard = /no microSD card/.test(error.message);
    cardUnreadable = !!error.cardUnreadable;   // a card is there, but not one the device can read (firmware 0.9.5 on)
    cardListed = false;
  }
  state.cardUnreadable = cardUnreadable;
  stepBar(0.75, 0.95);
  const listing = await state.board.list();
  // A device with no game that sent neither the card's files nor how many games it holds did not get through to its card. Until
  // 8 December the page called that card empty ("No ROMs found"), with the games still on it (the owner: a tester's card "stopped working").
  state.cardSilent = !cardListed && !noCard && !cardUnreadable && listing.counted === null && !listing.files.length;
  // The device did not send its game list (the card's files came, the list did not): the page says so, and does not call its games
  // "Not recognised" or the card empty (3 December).
  state.listUnanswered = listing.answered === false;
  // The device's list of the whole card ends at 4000 entries, and a file just added to the top folder is the last one in it: on a card with that
  // much DLC a game was missing from the page (a tester, 30 December). The game list names the top folder's and /roms' files by themselves.
  if (state.entries.length) {
    const listed = new Set(state.entries.map((e) => e.path.toLowerCase()));
    for (const f of listing.files) if (f.size != null && !listed.has(f.path.toLowerCase())) state.entries.push({ type: "file", path: f.path, size: f.size });
  }
  tellListing(listing);
  state.nowPath = listing.nowPlayingPath || "";
  state.nowName = listing.nowPlaying || "";
  // Every game file on the card is a row (the owner, 30 November: the list showed only the files the board's answer named, and that answer
  // lost lines on the way). What a file is, is the board's reading of its content, not its name; a file it does not know says so.
  const known = new Map(listing.files.filter((f) => f.game).map((f) => [f.path.toLowerCase(), f]));
  const sizeOf = (f) => (f.size != null ? f.size : (state.entries.find((e) => e.path === f.path) || {}).size || 0);
  const cardFiles = state.entries.length ? state.entries.filter((e) => e.type === "file") : listing.files;   // (no card listing: the board's own)
  state.roms = [];
  for (const file of cardFiles) {
    if (!isGameFile(file.path)) continue;
    const key = file.path.toLowerCase();
    const is = known.get(key);
    // The Smart and Pix apps' games: the main app does not list them (it cannot play them); they are found by the names those apps load.
    const said = listing.files.find((f) => f.app && f.path.toLowerCase() === key);   // (firmware 0.9.13 on finds them under any name, in any folder of /roms)
    const app = APP_GAMES.find(([path, , , kind]) => path === key || (said && said.app === kind));
    if (is) state.roms.push({ path: file.path, game: is.game, device: is.device, family: is.family, size: sizeOf(file) });
    else if (app) state.roms.push({ path: file.path, game: app[1], device: app[2], size: sizeOf(file), app: app[0] });
    else state.roms.push({ path: file.path, game: null, device: null, size: sizeOf(file) });
    known.delete(key);
  }
  for (const f of known.values()) state.roms.push({ path: f.path, game: f.game, device: f.device, family: f.family, size: sizeOf(f) });   // (the game in the chip itself)
  for (const rom of state.roms) {   // a Meets, an On or a Some: kept from the upload, where the file's own bytes said which
    const kind = state.meetsKind.get(rom.path.toLowerCase());
    if (kind) rom.meetsKind = kind;
  }
  await lookAtUnknown();
  const placed = afterPlacing ? [] : await placeByItself();
  if (placed.length) {
    await refresh(true);
    if (place === "games" && !state.listUnanswered) say(`${placed.join(", ").replace(/, ([^,]*)$/, " and $1")} ${placed.length > 1 ? "are" : "is"} in your games now.`);
    return;
  }
  state.roms.sort((a, b) => familyOrder(a) - familyOrder(b) || baseName(a.path).localeCompare(baseName(b.path), undefined, { sensitivity: "base" }));
  if (noCard) { say("No microSD card found. Put one in, then press Refresh."); return; }
  // Re-seating comes first: a good card can fail to start once, and nobody should format one for that.
  if (cardUnreadable) { say("The microSD card can't be read. Take it out, put it back in, then press Refresh. If it still can't be read, format it as FAT32 (or MS-DOS (FAT) on a Mac).", "error"); return; }
  if (state.cardSilent) { say("The microSD card isn't responding. Take it out, put it back in, then press Refresh.", "error"); return; }
  if (state.listUnanswered && place !== "borders" && place !== "dialog") {   // (the borders do not come from the game list)
    say(`The device did not send its game list. ${place === "games" ? "Press Refresh." : "Press Disconnect, then connect again."}`, "error");
    return;
  }
  if (place !== "games") return;   // (read again after a border was put on: the games' own line stays as it was)
  say(state.roms.length ? "" : "No ROMs on the microSD card yet. Press Upload ROM to add one.");
}

// A Pix or a Smart someone copied onto the card under a name of its own, or into a folder (30 December: "Not recognised", for people whose files
// were fine). Their apps look for one name in the card's top folder, so the page puts the file there by itself (placeByItself), and asks where
// there is something to choose: several files for one game, or that game on the card already (the button, addToGames).
// rom.own: that name. rom.unsupported: a Pix that cannot be played. What a file is, is read once.
const looked = new Map();
async function lookAtUnknown() {
  if (state.listUnanswered) return;   // (no file is known then)
  for (const rom of state.roms) {
    if (rom.game || (rom.size !== PIX_SIZE && rom.size !== SMART_SIZE)) continue;
    const key = `${rom.path} ${rom.size}`;
    if (!looked.has(key)) {
      try {
        let start = await state.board.fileStart(rom.path, 0x1000);
        if (!start) return;   // an older firmware
        const begins = (word) => String.fromCharCode(...start.subarray(0, word.length)) === word;
        let is = {};
        if (rom.size === SMART_SIZE && smartStart(start) >= 0) is = { own: SMART_PATH };
        else if (rom.size === PIX_SIZE && begins(PIX_OTHER_CHIP[0])) is = { unsupported: true };
        else if (rom.size === PIX_SIZE && begins(PIX_HEADER)) {
          start = await state.board.fileStart(rom.path, PIX_CODE[1]);
          const own = pixPath(start);
          is = own ? { own } : { unsupported: true };
        }
        looked.set(key, is);
      } catch (error) {
        if (!state.board) throw error;
        console.warn(`${rom.path}: ${error.message}`);   // (it stays "Not recognised")
        continue;
      }
    }
    Object.assign(rom, looked.get(key));
  }
}

// The one file for a game the card does not have yet goes to its place without a question (the owner, 30 December). Returns the games' names.
async function placeByItself() {
  const placed = [];
  for (const [own, name] of APP_GAMES) {
    const found = state.roms.filter((rom) => rom.own === own && !rom.game);
    if (found.length !== 1 || appFile(own)) continue;
    const [rom] = found, seen = looked.get(`${rom.path} ${rom.size}`);
    if (seen.kept) continue;   // it did not work before: the button is there
    try {
      if (own === SMART_PATH && !isKnownSmart(await smartBeginning(rom.path))) { seen.kept = true; continue; }
      await state.board.move(rom.path, own);
      looked.delete(`${rom.path} ${rom.size}`);
      placed.push(name);
    } catch (error) {
      if (!state.board) throw error;
      seen.kept = true;
      console.warn(`${rom.path}: ${error.message}`);
    }
  }
  return placed;
}

// Is this the game the board is playing? By its path when the board gives it (firmware of 24 November on), else by its name, which the board
// cuts at 23 characters.
function isPlaying(rom) {
  if (state.nowPath) return rom.path.toLowerCase() === state.nowPath.toLowerCase();
  const running = state.nowName.toLowerCase(), name = baseName(withoutBin(rom.path)).toLowerCase();
  return !!running && (name === running || (running.length >= 23 && name.startsWith(running)));
}

function companionsOf(romPath) {
  const base = withoutBin(romPath).toLowerCase();
  const name = baseName(withoutBin(romPath)).toLowerCase();
  const wanted = new Set(COMPANION_ENDINGS.map((ending) => base + ending).concat("/previews/" + name + ".prv"));
  if (base === "/pix_party") wanted.add("/pix.sav");   // the Pix Party keeps its save under the older name
  return state.entries.filter((e) => e.type === "file" && wanted.has(e.path.toLowerCase())).map((e) => e.path);
}

// ---- is there a newer firmware --------------------------------------------------------------------------------------------------

// The latest release: from the GitHub folder config.json names (webapp/firmware in the repo, read at raw.githubusercontent.com: that works
// when the repository is public). While it is private, or offline, the copy next to the page (firmware/manifest.json) is used instead.
// `device`: whose release (devices.js); every device's has the same version number.
export async function latestRelease(device) {
  const source = { ...loadSource(await loadConfig()), folder: DEVICES[device || DEFAULT_DEVICE].folder };
  try {
    return { source, manifest: await fetchManifest(source) };
  } catch (error) {
    if (source.mode !== "github") throw error;
    const bundled = { ...source, mode: "bundled" };
    return { source: bundled, manifest: await fetchManifest(bundled) };
  }
}

// What is new, from the manifest: plain text, in which [words](https://...) is a link.
function showNote(box, text) {
  box.replaceChildren(...text.split(/(\[[^\]]+\]\(https:\/\/[^\s)]+\))/).filter(Boolean).map((part) => {
    const link = part.match(/^\[([^\]]+)\]\((https:\/\/[^\s)]+)\)$/);
    return link ? Object.assign(document.createElement("a"), { textContent: link[1], href: link[2], target: "_blank", rel: "noopener" }) : part;
  }));
}

// Compares the version the board runs with the latest release. The Install button is the coloured one while there may be something to
// install (no board read yet, a new version, or the check failed) and a plain one once the board is known to be up to date. With a new
// version for a board that runs an older one it says "Update Tamacube".
// What is new in the newest release (tools/release_note.txt) shows under the line all the time, from the moment the page opens, except
// for a connected device that already has that version.
let updateCheck = 0;   // the newest call: an older one that answers late changes nothing
async function showUpdateStatus(board) {
  const line = $("update-line"), note = $("update-note"), check = ++updateCheck;
  note.hidden = true;
  const needsInstall = (yes, update = false) => {
    $("install-button").classList.toggle("main", yes);
    $("install-button").textContent = update ? "Update Tamacube" : "Install Tamacube";
  };
  if (!board || !board.version) {
    line.textContent = "Connect your device to check for updates.";
    needsInstall(true);
    try {
      const { manifest } = await latestRelease(null);
      if (check !== updateCheck) return;
      line.textContent = `New version ${manifest.version} is now available.`;
      showNote(note, manifest.note || "");
      note.hidden = !note.textContent;
    } catch (error) { /* offline: the line asks for the device as before */ }
    return;
  }
  try {
    const { manifest } = await latestRelease(deviceOf(board));
    if (check !== updateCheck) return;
    const behind = compareFirmware(board, manifest) < 0;
    line.textContent = behind ? `New version ${manifest.version} is now available.` : "Currently up to date.";
    showNote(note, behind && manifest.note ? manifest.note : "");
    note.hidden = !note.textContent;
    needsInstall(behind, behind);
  } catch (error) {
    if (check !== updateCheck) return;
    line.textContent = "Could not check for updates.";
    needsInstall(true);
  }
}

// ---- connecting -------------------------------------------------------------------------------------------------------------------

function connectionLost(text) {
  looked.clear();   // the next card may have another file under the same name
  state.link = null;
  state.board = null;
  state.entries = [];
  state.roms = [];
  state.busy = false;
  showConnection(text);
  showUpdateStatus(null);
  tell("disconnected");
  render();
}

// showGames: the games list opens with the connection (Connect board in step 2); from the border window it stays folded.
// What the bar says while a connection is made, by the section it was made from (the owner, 26 November).
const CONNECT_LABELS = { games: "Reading your games", borders: "Reading your borders", gallery: "Reading your borders", dialog: "Connecting to your device", multi: "Connecting to your device", dlc: "Checking your game", shots: "Looking for screenshots", mods: "Connecting to your device" };

async function connect(showGames = true, where = "games") {
  const connecting = CONNECT_LABELS[where] || "Connecting to your device";
  state.showGames = showGames;
  connectSpan = where === "multi" && afterConnect ? 0.45 : 1;   // the rest of the bar: copying the game
  state.connectPlace = where;   // (the multiplayer tab lets go again when the device plays a game it cannot link)
  if (noSerial) {
    showConnection(NO_SERIAL);
    return;
  }
  if (params.has("fake")) {   // a board that is a list in memory, to try the page without hardware
    const { FakeBoard } = await import("./fake-board.js");
    await work(connecting, async () => {   // (as a real connection: the board is set inside the job, a moment for the bar)
      await new Promise((r) => setTimeout(r, 600));
      state.board = new FakeBoard();
      state.link = state.board;
      showConnection("Connected: a pretend device (no hardware).");
      showUpdateStatus(state.board);
      tell("connected", { link: state.link, board: state.board, where: state.connectPlace });
      await refresh();
      if (where === "multi" && afterConnect) await afterConnect(state.pendingListing, state.board);
    }, where);
    connectSpan = 1;
    return;
  }
  // The browser's own window asks for the port: the page shows nothing beside it (the owner, 2 December). The bar starts once a port is picked.
  if (locked()) return;
  let port = null, pickFailed = null;
  try {
    port = await pickPort();
  } catch (error) {
    if (error && error.name === "NotFoundError") { showConnection("No device chosen."); return; }   // the chooser was closed
    pickFailed = error;
  }
  await work(connecting, async () => {
    if (pickFailed) throw pickFailed;
    showConnection("Connecting...");
    progressStep(connecting, 0, 0.05 * connectSpan);
    try {
      await openOn(port);
    } catch (error) {
      if (!error.refusedWithoutReset) throw error;
      const go = confirm("The browser could not open the device without restarting it. That usually means another tab or program has the device open: close it and try again.\n\nOr go on: the device restarts and reloads its game, which takes a few seconds.");
      if (!go) { say(""); showConnection("Not connected: the device was left alone."); return false; }
      await openOn(port, { plain: true });
    }
    if (where === "multi" && afterConnect) await afterConnect(state.pendingListing, state.board);   // inside the same bar
  }, where);
  connectSpan = 1;
}

// Opens the port and talks to the board. plain: the way that restarts the board; otherwise the gentle way, which leaves its game alone.
export async function openOn(port, { plain = false, seconds = 30 } = {}) {
  const link = new SerialLink(port, noticeBoardLine);
  link.onClosed = () => { if (state.link === link) connectionLost("The device was unplugged."); };
  await link.open({ plain });
  stepBar(0.05, 0.15);
  const board = new Board(link);
  try {
    if (!(await board.handshake(seconds))) throw new Error("Connected, but the device did not answer.");
  } catch (error) {
    await link.close();
    throw error;
  }
  state.link = link;
  state.board = board;
  showConnection(`Connected: Tamacube firmware ${board.versionText}.`);
  stepBar(0.15, 0.75);
  showUpdateStatus(board);
  if (!board.app) {   // (the Pix's and the Smart's apps leave the clock alone)
    try { console.log("[tamacube] board clock: " + (await board.syncClock())); }   // (never stops the connection)
    catch (error) { console.log("[tamacube] board clock not synced: " + error.message); }
  }
  tell("connected", { link, board, where: state.connectPlace });
  await refresh();
}

// The device restarts when its game is switched (or its menu restarts it), and the port can stay open through that: the page kept the old game
// list (the owner, 26 November). Its boot line is noticed among the lines nobody asked for; once the game has loaded it is read again.
let restartTimer = null;
function noticeBoardLine(line) {
  tell("line", line);   // (a screenshot just taken shows at once)
  if (!/\[tama\] Tama-emu32 \S+ boot|^\[(smart|pix)\] boot$/.test(line) || !state.board) return;
  clearTimeout(restartTimer);
  restartTimer = setTimeout(readAgainAfterRestart, 6000);   // (a game takes a few seconds to load before the device answers)
}
async function readAgainAfterRestart() {
  if (!state.board) return;
  if (locked()) { restartTimer = setTimeout(readAgainAfterRestart, 2000); return; }
  const where = state.connectPlace || "games";
  connectSpan = where === "multi" && afterConnect ? 0.45 : 1;
  await work(CONNECT_LABELS[where] || "Connecting to your device", async () => {
    if (!(await state.board.handshake(30))) throw new Error("The device restarted and did not answer. Press Disconnect, then connect again.");
    showConnection(`Connected: Tamacube firmware ${state.board.versionText}.`);
    tell("connected", { link: state.link, board: state.board, where });
    await refresh();
    if (where === "multi" && afterConnect) await afterConnect(state.pendingListing, state.board);
  }, where);
  connectSpan = 1;
}

// Lets go of the port without ending the job that is running (the installer needs it for itself). Returns the port, or null.
export async function releasePort() {
  const link = state.link;
  if (!link) return null;
  looked.clear();
  state.link = null;
  state.board = null;
  state.entries = [];
  state.roms = [];
  showConnection("Installing...");
  tell("disconnected");
  await link.close();
  render();
  return link.port;
}

async function disconnect() {
  if (state.linking) {   // a link is running: stop it, give it a moment to tell the board, then let go of the port
    tell("stoplink");
    for (let i = 0; i < 60 && state.linking; i++) await new Promise((resolve) => setTimeout(resolve, 50));
  }
  if (state.link) await state.link.close();
  connectionLost("Not connected.");
  say("");
}

// ---- what the buttons do ------------------------------------------------------------------------------------------------------------

// Moves loose games into their family's folder of /roms, their saved games with them. Returns [name, folder] of each one moved.
// Only freshly uploaded games come here: the board lists a game by what it is wherever its file lies, so the ones already on the
// card are left where they are (a "Sort into folders" button was taken out the day it was added: the owner, 30 November).
async function sortIntoFolders(roms) {
  const moved = [];
  for (const rom of roms) {
    const folder = folderFor(rom);
    if (!folder) continue;
    const target = join(folder, baseName(rom.path));
    if (state.entries.some((e) => e.path.toLowerCase() === target.toLowerCase())) continue;   // one of that name is there already
    if (!pathFits(target, state.board.longestPath)) continue;   // the device would not list it there: it stays in /roms, where it does
    const companions = companionsOf(rom.path).filter((file) => !file.startsWith("/previews/"));   // the board makes a new picture
    await state.board.move(rom.path, target);
    for (const file of companions) await state.board.move(file, join(folder, baseName(file)));
    if (state.meetsKind.has(rom.path.toLowerCase())) state.meetsKind.set(target.toLowerCase(), state.meetsKind.get(rom.path.toLowerCase()));
    moved.push([baseName(withoutBin(rom.path)), folder]);
  }
  return moved;
}

// A ROM goes to /roms, the board says what it is, and it is moved into that family's folder (/roms/iD L ...), where the card has one.
// The Smart's dump: its app looks for one name, in the card's top folder.
const SMART_PATH = "/smart.bin", SMART_SIZE = 0x1000000, SMART_HEADER = "GP-SPIF-HEADER--";
const SMART_CODE = [0x30000, 0xA0000], SMART_KNOWN = ["904a18b4", "8f4e666d"];   // a stretch of the program, and its checksum: English; Japanese (Mint and Niziu)
// The community's English patch card is the whole game with a card's 1,024 bytes in front of it.
const SMART_PATCH_CARD = 0x400;
const smartStart = (bytes) => [0, SMART_PATCH_CARD].find((at) => String.fromCharCode(...bytes.subarray(at, at + SMART_HEADER.length)) === SMART_HEADER) ?? -1;
// The Smart's flash out of such a file, as long as the chip; null: not a Smart.
function smartOf(bytes) {
  if (bytes.length !== SMART_SIZE && bytes.length !== SMART_SIZE + SMART_PATCH_CARD) return null;
  const at = smartStart(bytes);
  if (at < 0) return null;
  if (!at) return bytes.length === SMART_SIZE ? bytes : null;
  const flash = new Uint8Array(SMART_SIZE).fill(0xff);
  flash.set(bytes.subarray(at, at + SMART_SIZE));
  return flash;
}
// The first part of a Smart on the card, up to the end of what isKnownSmart reads.
async function smartBeginning(path, progress) {
  const start = await state.board.fileStart(path, SMART_CODE[1] + SMART_PATCH_CARD, progress);
  return start.subarray(Math.max(smartStart(start), 0));
}
const isKnownSmart = (bytes) => SMART_KNOWN.includes(hex32(crc32(bytes.subarray(...SMART_CODE))));
// A reader that lost bytes on the way ran over the chip's end and began again: the header is there a second time, near the end.
const isTornSmart = (bytes) => new TextDecoder("latin1").decode(bytes.subarray(-0x20000)).includes(SMART_HEADER);

// The Pix's dumps go to the names its app looks for, too. Told by a stretch of the program and its checksum, as the app does it (pix_rom_id in
// tools/pix/pc_core/pix_machine.h). A Pix on its other chip, or another version, cannot be played. Null: not a Pix.
const PIX_SIZE = 0x800000, PIX_HEADER = "SNC7320A", PIX_CODE = [0x1000, 0x21000];
const PIX_KNOWN = { "58dbbbd0": "/pix_party.bin", "81450a54": "/pix_v3.bin" };
const PIX_OTHER_CHIP = ["PGpssiipps", 0x80000, "YKP_HEAD"];   // how a dump of that one begins, and what stands further on
const PIX_UNSUPPORTED = "This version of the Pix is not supported. Pix Party and Pix wave 2 work.";
const pixPath = (bytes) => PIX_KNOWN[hex32(crc32(bytes.subarray(...PIX_CODE)))];
function pixOf(bytes) {
  const has = (at, word) => String.fromCharCode(...bytes.subarray(at, at + word.length)) === word;
  const [start, at, mark] = PIX_OTHER_CHIP;
  if (has(0, start) && has(at, mark)) return { problem: PIX_UNSUPPORTED };
  if (!has(0, PIX_HEADER)) return null;
  if (bytes.length !== PIX_SIZE) return { problem: "This Pix ROM is damaged, pieces of it are missing. Dump it again." };
  const path = pixPath(bytes);
  return path ? { path } : { problem: PIX_UNSUPPORTED };
}

// Downloads, TamaSma Cards and Tama-Go figures are not games: Upload ROM leaves them out and says where they go. After what stands there already.
function pointToDlc(dlc) {
  if (!dlc.length) return;
  const box = $("file-message"), link = document.createElement("a");
  link.href = "#dlc";
  link.textContent = "Load DLC";
  const what = dlc.length === 1 ? `${dlc[0].file.name} is ${dlc[0].kind}, not a game. Add it` : `${dlc.length} of these files are DLC, not games. Add them`;
  if (box.textContent) box.append(document.createElement("br"));   // (a line of its own)
  box.append(`${what} under `, link, ".");
  box.scrollIntoView({ block: "nearest" });
}

async function uploadFiles(fileList) {
  const chosen = [...fileList], files = [], dlc = [];
  for (const file of chosen) {
    const kind = await dlcKind(file).catch(() => null);   // (a folder, or a file that has moved: not a download)
    if (kind) dlc.push({ file, kind });
    else if (ROM_ENDING.test(file.name)) files.push(file);
  }
  if (!files.length && dlc.length) {
    say("", "error");
    pointToDlc(dlc);
    return;
  }
  if (!files.length) {
    if (chosen.length) say("Only .bin and .bin.sav files can be added here.", "error");
    return;
  }
  if (!state.board) return;
  await work("Uploading...", async () => {
    const sent = [], notes = [];   // notes: what is to be said about a file
    // One bar, and it is the bytes the device has taken, of all the files chosen: 95 % of it; the rest is reading the card afterwards.
    const total = files.reduce((sum, f) => sum + f.size, 0) || 1;
    let before = 0;   // the bytes of the files done with
    setProgress("", 0);
    for (let i = 0; i < files.length; i++) {
      const file = files[i];
      // The same game file anywhere the board looks for games is the one to replace: a second copy would show twice in its list.
      let bytes = new Uint8Array(await file.arrayBuffer());
      const smart = smartOf(bytes);
      if (smart) bytes = smart;
      if (smart && isTornSmart(bytes)) { notes.push("This Smart ROM is damaged, pieces of it are missing. Dump it again."); before += file.size; continue; }
      const pix = smart ? null : pixOf(bytes);
      if (pix && pix.problem) { notes.push(pix.problem); before += file.size; continue; }
      const own = smart ? SMART_PATH : pix ? pix.path : null;   // the one place its app looks in
      const there = own ? appFile(own)   // (the device may play it from a folder: replaced there)
        : state.entries.find((e) => e.type === "file" && isGameFile(e.path) && baseName(e.path).toLowerCase() === file.name.toLowerCase());
      const path = there ? there.path : own || join("/roms", file.name);
      if (!pathFits(path, state.board.longestPath)) {
        notes.push(`The name "${file.name}" is too long for the device. Shorten it to ${nameRoom("/roms", romEnding(file.name), state.board.longestPath)} characters or less and try again.`);
        before += file.size;
        continue;
      }
      if (there && !confirm(own ? replaceQuestion(own) : `${path} is already on the card. Replace it?`)) { before += file.size; continue; }
      if (smart && !isKnownSmart(bytes)) notes.push("This version of the Smart will run slowly.");
      if (bytes.length >= MEETS_BUILD_OFFSET + 4) {
        const word = new DataView(bytes.buffer).getUint32(MEETS_BUILD_OFFSET, true);
        state.meetsKind.set(path.toLowerCase(), ON_BUILDS.has(word) ? "ON" : SOME_BUILDS.has(word) ? "SOME" : "Meets");
      }
      if (files.length > 1) barLabel = `Uploading ${i + 1} of ${files.length}`;
      await state.board.upload(path, bytes, (done) => setProgress("", (before + done) / total * 0.95));
      before += file.size;
      looked.delete(`${path} ${bytes.length}`);
      sent.push(path.toLowerCase());
    }
    if (!sent.length) {
      if (!notes.length) return false;
      say(notes.join(" "), "error");
      pointToDlc(dlc);
      return false;
    }
    barLabel = "Reading your games";
    setProgress("", 0.95);
    await refresh();
    if (state.listUnanswered) { say("Uploaded, but the device did not send its game list. Press Refresh.", "error"); return; }   // (what the new files are is not known yet)
    const fresh = state.roms.filter((r) => sent.includes(r.path.toLowerCase()));
    const moved = await sortIntoFolders(fresh);
    if (moved.length) await refresh();
    const unknown = fresh.filter((r) => !r.game).map((r) => baseName(r.path));
    const where = moved.length ? " " + moved.map(([name, folder]) => `${name} is in ${folder}.`).join(" ") : "";
    const more = notes.map((note) => " " + note).join("");
    if (unknown.length) say(`Uploaded, but the device does not know ${unknown.join(", ")} as a game: it will not be in its game list.${where}${more}`, "error");
    else say("Uploaded." + where + more);
    pointToDlc(dlc);
  });
}

const replaceQuestion = (own) => `The ${appGame(own)} is already on the card. Replace it?\n\nYour save will also be lost.`;

// A Pix or a Smart that lies elsewhere on the card goes to the one place its app looks in (lookAtUnknown).
async function addToGames(rom) {
  const there = appFile(rom.own), name = appGame(rom.own);
  if (there && !confirm(replaceQuestion(rom.own))) return;
  await work("Adding to your device", async () => {
    if (rom.own === SMART_PATH) {
      const start = await smartBeginning(rom.path, (done, all) => stepBar(done / all * 0.7, 0.7));
      if (!isKnownSmart(start)) {   // damaged, or another version: only the whole file tells
        say("This Smart ROM may be damaged. Press Upload ROM and choose it on your computer, so all of it gets checked.", "error");
        return false;
      }
    }
    if (there) await state.board.remove(there.path);
    await state.board.move(rom.path, rom.own);
    looked.delete(`${rom.path} ${rom.size}`);
    await refresh();
    say(`${name} is in your games now.`);
  });
}

// A game: its file and the saves that go with it are renamed together.
async function renameGame(rom) {
  const ending = romEnding(rom.path);   // ".bin", or a tamaemu save's ".bin.sav": the new name keeps it
  const stem = rom.path.slice(0, rom.path.length - ending.length);
  const old = baseName(stem);
  const answer = prompt("New name for this game:", old);
  const name = answer && answer.trim().replace(ROM_ENDING, "");
  if (!name || name === old) return;
  if (/[\/\\]/.test(name)) { say("A name cannot have a / in it.", "error"); return; }
  const target = join(parentOf(rom.path), name + ending);
  if (!pathFits(target, state.board.longestPath)) { say(`That name is too long for the device: at most ${nameRoom(parentOf(rom.path), ending, state.board.longestPath)} characters here.`, "error"); return; }
  const companions = companionsOf(rom.path).filter((file) => !file.startsWith("/previews/"));   // the board makes a new picture for the new name
  await work("Renaming...", async () => {
    await state.board.move(rom.path, target);
    for (const file of companions) {
      await state.board.move(file, join(parentOf(file), name + file.slice(stem.length)));
    }
    await refresh();
    say(`${old} is now ${name}. Its resume point starts over; the save inside the game is kept.`);
  });
}

async function removeGame(rom) {
  const companions = companionsOf(rom.path);
  const app = APP_GAMES.find(([own]) => own === rom.app), save = app && !companions.some((path) => path.toLowerCase() === app[4]) && onCard(app[4]);
  if (save) companions.push(save.path);
  // (its save files and picture go with it, without being listed: the owner, 26 November)
  if (!confirm(`Delete ${baseName(withoutBin(rom.path))}\n\nYour save will also be lost\n\nThis cannot be undone.`)) return;
  await work("Removing", async () => {
    await state.board.remove(rom.path);
    for (const file of companions) await state.board.remove(file);
    await refresh();
    say(`Deleted ${baseName(withoutBin(rom.path))}.`);
  });
}

// ---- drawing it ---------------------------------------------------------------------------------------------------------------------

function button(label, onClick, disabled = false) {
  const b = document.createElement("button");
  b.type = "button";
  b.textContent = label;
  b.disabled = disabled;
  b.addEventListener("click", onClick);
  return b;
}

function headings(columns) {
  const head = $("file-head");
  head.replaceChildren();
  const tr = head.insertRow();
  for (const [text, shown] of columns) {   // a heading that is not shown is still read aloud
    const th = document.createElement("th");
    th.scope = "col";
    if (shown) th.textContent = text;
    else th.setAttribute("aria-label", text);
    tr.append(th);
  }
}

function emptyRow(body, columns, text) {
  const td = body.insertRow().insertCell();
  td.colSpan = columns;
  td.textContent = text;
}

function drawGames(body) {
  headings([["Game", true], ["Type", false], ["Size", true], ["Actions", false]]);
  if (!state.roms.length) emptyRow(body, 4, state.cardUnreadable ? "Card can't be read." : state.cardSilent ? "Card not responding." : "No ROMs yet.");
  for (const rom of state.roms) {
    const tr = body.insertRow();
    const playing = isPlaying(rom);
    const name = tr.insertCell();
    name.className = "name";
    name.title = rom.path;   // where the file is on the card
    name.textContent = baseName(withoutBin(rom.path));
    if (parentOf(rom.path) !== "/") {
      const where = document.createElement("span");
      where.className = "quiet";
      where.textContent = "  " + parentOf(rom.path);
      name.append(where);
    }
    const kind = tr.insertCell();
    kind.className = "kind";
    kind.textContent = rom.game ? gameKind(rom) + (playing ? " (playing)" : "") : state.listUnanswered ? "" : rom.own ? appGame(rom.own) : rom.unsupported ? "Not supported" : "Not recognised";
    if (rom.unsupported) {
      kind.classList.add("unknown");
      kind.title = PIX_UNSUPPORTED;
      kind.setAttribute("aria-description", kind.title);
    } else if (!rom.game && !rom.own && !state.listUnanswered) {
      kind.classList.add("unknown");
      kind.title = "The device does not know this file as a game, so it is not in its game list.";
      kind.setAttribute("aria-description", kind.title);   // (a title alone is only there for a mouse)
    }
    const size = tr.insertCell();
    size.className = "size";
    size.textContent = megabytes(rom.size);
    const actions = tr.insertCell();
    actions.className = "actions";
    const fixed = !!rom.app && rom.path.toLowerCase() === rom.app;
    const rename = button("Rename", () => renameGame(rom), locked() || playing || fixed);
    const del = button("Delete", () => removeGame(rom), locked() || playing);
    for (const b of [rename, del]) b.setAttribute("aria-label", `${b.textContent} ${name.firstChild.textContent}`);   // read aloud, each says which game it is for
    if (playing) rename.title = del.title = "The device is playing this game";
    else if (fixed) rename.title = `The ${rom.device === "smart" ? "Smart" : "Pix"} app looks for this exact name`;
    for (const b of [rename, del]) if (b.title) b.setAttribute("aria-description", b.title);
    actions.append(rename, " ", del);
    if (rom.own && !rom.game) {
      const there = appFile(rom.own);
      const add = button("Add to device", () => addToGames(rom), locked() || (!!there && isPlaying(there)));
      add.classList.toggle("main", !there);   // (yellow while the device has none)
      add.setAttribute("aria-label", `Add ${name.firstChild.textContent} to device`);
      actions.prepend(add, " ");
      tr.className = "waiting";
    }
  }
}

function render() {
  const connected = !!state.board;
  tell("state");   // (the tabs' own buttons)
  each(".connect-button", (b) => { b.hidden = connected; b.disabled = locked(); });
  each(".disconnect-button", (b) => { b.hidden = !connected; b.disabled = state.busy; });
  $("install-button").disabled = locked();
  if (state.busy) {   // working: the list stays as it was until the bar is full (work draws it then)
    for (const id of ["upload-button", "refresh-button"]) $(id).disabled = true;
    document.querySelectorAll("#file-rows button").forEach((b) => { b.disabled = true; });
    return;
  }
  $("files").hidden = !connected || !state.showGames;
  for (const id of ["upload-button", "refresh-button"]) $(id).hidden = $("files").hidden;   // (they sit in the connection's row)
  $("roms-hint").hidden = connected;
  $("games-folded").hidden = !connected || state.showGames;
  if (connected && !state.showGames)
    $("games-count").textContent = `${state.roms.length} game${state.roms.length === 1 ? "" : "s"} on the card.`;
  if (!connected) return;

  for (const id of ["upload-button", "refresh-button"]) $(id).disabled = locked();

  const body = $("file-rows");
  body.replaceChildren();
  drawGames(body);
}

// ---- wiring -------------------------------------------------------------------------------------------------------------------------

const PLACE_OF_PANEL = { "panel-home": "games", "panel-dlc": "dlc", "panel-screenshots": "shots", "panel-mods": "mods", "panel-multiplayer": "multi", "panel-crashes": "crash" };
each(".connect-button", (b) => b.addEventListener("click", () => connect(true, PLACE_OF_PANEL[b.closest('main > div').id])));
$("show-games").addEventListener("click", () => { state.showGames = true; render(); });
each(".disconnect-button", (b) => b.addEventListener("click", disconnect));
$("refresh-button").addEventListener("click", () => work("Reading your games", refresh));
$("upload-button").addEventListener("click", () => $("upload-input").click());
$("upload-input").addEventListener("change", (event) => { uploadFiles(event.target.files); event.target.value = ""; });
const drop = $("files");
drop.addEventListener("dragover", (event) => { event.preventDefault(); });
drop.addEventListener("drop", (event) => { event.preventDefault(); uploadFiles(event.dataTransfer.files); });
render();
showUpdateStatus(null);   // the newest release and what is new in it, before any device is connected
