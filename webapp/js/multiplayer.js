// The multiplayer ("Connectivity"): a pretend Tamagotchi (the board's emulator core built for WebAssembly) that your board links with.
// Taken over from the old web manager's script (web/js/app.js): the pretend Tamagotchi, its character pickers and the link are the same code.
// The connection is not made here: files.js (the Connect board button on either tab) opens the board and tells this module through
// events: tamacube:connected {link, board}, tamacube:listing (the card's games, as board.list() gives them), tamacube:disconnected and
// tamacube:stoplink. This module tells the page when a link is running (tamacube:linkstate) so that the file browser leaves the serial line alone.
import { Partner, CHARACTERS, GAME_PLUS_COLOR, GAME_ID_L, GAME_PS } from "./partner.js";
import { PS_ROM_NAMES } from "./ps-characters.js";
import { IDL_BY_ID, IDL_GROUPS } from "./idl-characters.js";
import { BoardLink, showsWaiting } from "./partner-link.js";
import { characterSheet } from "./character-art.js";
import { TamagoPartner, runTamagoLink, wayToTamagoLink, CHARACTERS as TAMAGO_CHARACTERS, CHARACTER_GROUPS as TAMAGO_GROUPS } from "./tamago-link.js";
import { disconnectBoard, setAfterConnect, setProgress, runJob } from "./files.js";
import { crc32 } from "./checksums.js";

const $ = (id) => document.getElementById(id);

// The games the pretend Tamagotchi can play, by the name the board gives them.
// What a game file is, from the board's own reading of it: the emulator profile the board gives each ROM by its content ("[roms]
// /idl.bin -> iD L E [idl]", firmware of 23 November on). The name ("iD L E", "Spacey") is for showing only: since 18 November the board
// names a game by its version, and the page turned the iD L E away as not an iD L. A board on older firmware sends only the name: then
// the name is looked up, exactly.
const KIND_BY_TITLE = { "Plus Color": "plus-color", "iD L": "idl", "iD L E": "idl", "P's": "ps", "Tama-Go": "tamago", "Friends": "friends" };
const PARTNER_BY_KIND = { "plus-color": GAME_PLUS_COLOR, "idl": GAME_ID_L, "ps": GAME_PS };   // the games a pretend Tamagotchi can play
function gameKind(f) {
  return !f ? null : f.device || KIND_BY_TITLE[f.game] || null;
}
function partnerGameOf(f) {
  return PARTNER_BY_KIND[gameKind(f)];
}
function isTamagoKind(f) {
  const kind = gameKind(f);
  return kind === "tamago" || kind === "friends";
}
const GAME_TAMA_GO = 3;   // (the Tama-Go has no number in partner.js: its pretend toy is tamago-link.js)
const PLAY_ON_MS = 15 * 60 * 1000;   // after a link the other Tamagotchis play on for so long
const state = { tgSpecies: 0, idlSpecies: IDL_BY_ID.indexOf("Mametchi"), psCount: 1, psSpecies: [PS_ROM_NAMES.indexOf("Mametchi"), PS_ROM_NAMES.indexOf("Memetchi"), PS_ROM_NAMES.indexOf("Kuchipatchi")], psNames: loadPsNames(), idlName: loadIdlName(), muted: [], species: CHARACTERS.indexOf("Memetchi"), partnerRun: null, partnerRom: null, link: null, board: null, listing: null, busy: false };

// ---- small helpers ----------------------------------------------------------------------------------------------------------

function log(text, kind = "") {
  const line = document.createElement("div");
  if (kind) line.className = kind;
  line.textContent = `${new Date().toLocaleTimeString()}  ${text}`;
  const box = $("log");
  const atEnd = box.scrollTop + box.clientHeight >= box.scrollHeight - 8;
  box.appendChild(line);
  while (box.childElementCount > 500) box.firstChild.remove();
  if (atEnd) box.scrollTop = box.scrollHeight;
}

// Something that keeps a link from working: into the log and, in red, onto the tab's own message line (the log is folded away under
// "Trouble?", where nobody looks while a link does not start: 3 December).
function problem(text) {
  log(text, "err");
  $("multi-message").textContent = text;
  $("multi-message").className = "error";
}

// The board names the game it runs after its file ("plus_color" for /plus_color.bin).
// The board names the game it plays by its file name without ".bin", cut at 23 characters ("fw_pluscolor_v040_2008-11-14" came as
// "fw_pluscolor_v040_2008-", and the page said the board had not told it the game, 23 November). Firmware from that day also gives the
// whole path ("[roms] playing file /..."): that is used when it is there; with only the name, a name at the limit matches the file it
// begins.
const PLAYING_NAME_LIMIT = 23;
function isPlaying(file) {
  const listing = state.listing;
  if (listing && listing.nowPlayingPath) return file.path.toLowerCase() === listing.nowPlayingPath.toLowerCase();
  const running = listing && listing.nowPlaying ? listing.nowPlaying.toLowerCase() : "";
  const name = baseName(file.path).replace(/\.bin$/i, "").toLowerCase();
  return !!running && (name === running || (running.length >= PLAYING_NAME_LIMIT && name.startsWith(running)));
}

function megabytes(bytes) {
  if (bytes < 1048576) return Math.max(1, Math.round(bytes / 1024)) + " KB";
  return (bytes / 1048576).toFixed(bytes >= 10485760 ? 0 : 1) + " MB";
}

function baseName(path) {
  return path.split("/").pop();
}

// A dialog with your own buttons: buttons = [{key, label, primary, danger}]; resolves with the key pressed (null when dismissed).
function ask(title, bodyHtml, buttons) {
  return new Promise((resolve) => {
    const dialog = $("dialog");
    $("dialogTitle").textContent = title;
    $("dialogBody").innerHTML = bodyHtml;
    const row = $("dialogButtons");
    row.replaceChildren();
    let finished = false;
    const finish = (value) => { if (!finished) { finished = true; resolve(value); } };
    buttons.forEach((b) => {
      const button = document.createElement("button");
      button.type = "button";
      button.textContent = b.label;
      if (b.primary) button.className = "primary";
      if (b.danger) button.className = "danger";
      button.addEventListener("click", () => { finish(b.key); dialog.close(); });
      row.appendChild(button);
    });
    dialog.addEventListener("close", () => finish(null), { once: true }); // Escape
    dialog.showModal();
  });
}

function escapeHtml(text) {
  return text.replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
}

const progressUi = {
  show(title) { $("progressTitle").textContent = title; $("progressText").textContent = ""; $("progressBar").value = 0; $("progressDialog").showModal(); },
  set(fraction, text) { $("progressBar").value = Math.round(100 * Math.min(1, Math.max(0, fraction))); if (text !== undefined) $("progressText").textContent = text; },
  hide() { if ($("progressDialog").open) $("progressDialog").close(); },
};

$("progressDialog").addEventListener("cancel", (event) => event.preventDefault()); // Escape must not hide a running transfer

window.addEventListener("beforeunload", (event) => {
  if (state.busy) { event.preventDefault(); event.returnValue = ""; }
});
window.addEventListener("pagehide", () => { if (state.leaveLink) state.leaveLink(); });   // gone in the middle of a link: the device should not stay in USB link mode

// Runs `work` as the only thing happening: buttons off, progress dialog on (when a title is given).
async function busy(title, work) {
  if (state.busy) return undefined;
  state.busy = true;
  render();
  if (title) progressUi.show(title);
  try {
    return await work();
  } catch (error) {
    log(error.message || String(error), "err");
    await ask("Error", `<p>${escapeHtml(error.message || String(error))}</p>`, [{ key: "ok", label: "OK", primary: true }]);
    return undefined;
  } finally {
    progressUi.hide();
    state.busy = false;
    render();
  }
}

// ---- the pretend Tamagotchi ---------------------------------------------------------------------------------------------------

// The game file copy kept in the browser (IndexedDB), found by file name and size.
// The board's saved game for the Tama-Go, the Friends and the classics: two files taking turns ("<game>.sav", "<game>.sav2"), each a header
// ("TSAV", a number that grows with every save, the state's length and its CRC32) and the state. Returns the newest whole state, or null.
// A file from before the two-slot saves (the state alone, no header) is taken as it is.
function readSave(data) {
  if (data.length > 16 && data[0] === 0x54 && data[1] === 0x53 && data[2] === 0x41 && data[3] === 0x56) {
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    const seq = view.getUint32(4, true), length = view.getUint32(8, true), crc = view.getUint32(12, true);
    const state = data.subarray(16);
    return state.length === length && (crc32(state) >>> 0) === crc ? { seq, state } : null;   // cut short or damaged: not this one
  }
  return { seq: 0, state: data };
}

// progress(fraction): each of the two files is half of the way (a file that is not there counts as copied).
async function newestSave(board, romPath, progress = () => {}) {
  const base = romPath.replace(/\.bin$/i, "");
  const endings = [".sav", ".sav2"];
  let best = null;
  for (const [index, ending] of endings.entries()) {
    let data = null;
    const asked = performance.now();
    const took = () => `${((performance.now() - asked) / 1000).toFixed(1)} s`;   // (for the log: this copy has taken 15 s and more, and the cause is not known)
    try {
      data = await board.download(base + ending, (done, total) => progress((index + (total ? done / total : 1)) / endings.length));
      log(`Copied ${ending}: ${data.length} bytes in ${took()}`, "dev");
    } catch (error) { log(`No ${ending} to copy after ${took()}: ${error.message}`, "dev"); }
    progress((index + 1) / endings.length);
    const found = data ? readSave(data) : null;
    if (found && (!best || found.seq > best.seq)) best = found;
  }
  return best ? best.state : null;
}

const gameCopy = {
  open() {
    return new Promise((resolve, reject) => {
      const request = indexedDB.open("tama-emu32", 1);
      request.onupgradeneeded = () => request.result.createObjectStore("games");
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
  },
  key: (file) => `${baseName(file.path).toLowerCase()}:${file.size}`,
  async get(file) {
    try {
      const db = await this.open();
      return await new Promise((resolve) => {
        const request = db.transaction("games").objectStore("games").get(this.key(file));
        request.onsuccess = () => resolve(request.result instanceof Uint8Array && request.result.length === file.size ? request.result : null);
        request.onerror = () => resolve(null);
      });
    } catch (e) { return null; }  // no storage here: it is simply copied each time
  },
  async put(file, bytes) {
    try {
      const db = await this.open();
      await new Promise((resolve) => {
        const tx = db.transaction("games", "readwrite");
        tx.objectStore("games").put(bytes, this.key(file));
        tx.oncomplete = tx.onerror = tx.onabort = () => resolve();
      });
    } catch (e) { /* not kept */ }
  },
  async clear() {
    try {
      const db = await this.open();
      await new Promise((resolve) => { const tx = db.transaction("games", "readwrite"); tx.objectStore("games").clear(); tx.oncomplete = tx.onerror = () => resolve(); });
    } catch (e) { /* nothing kept */ }
  },
};

// ---- choosing the character of the pretend Tamagotchi: one panel with the same look for every game -----------------------------------
// The pictures are the games' own, made in this browser from the game file the page copies from the board (character-art.js; 29 November:
// they are Bandai's, so the page does not host them). Cells of 48 x 56 pixels, 8 across, in the order of the names. `url` stays null (names
// only) until the copy is made.
const SHEETS = {
  [GAME_PLUS_COLOR]: { url: null, names: CHARACTERS, devices: "plusDevices", note: "plusNote" },
  [GAME_ID_L]: { url: null, names: IDL_BY_ID, groups: IDL_GROUPS, devices: "idlDevices", note: "idlNote" },
  [GAME_PS]: { url: null, names: PS_ROM_NAMES, devices: "psDevices", note: "psNote" },
  // drawn by the game itself (character-art.js); cell 0 is "the same as the board's", then TAMAGO_CHARACTERS in order (1 Kinotchi ... 36 Otokitchi)
  [GAME_TAMA_GO]: { url: null, names: ["Same as my device's", ...TAMAGO_CHARACTERS.map((c) => c[1])], groups: TAMAGO_GROUPS, devices: "tamagoDevices", note: "tamagoNote" },
};

// Pixel art stays crisp only when each of its pixels covers a whole number of the screen's pixels: with the display scaled to 125 % a picture twice the size would
// give every pixel 2.5 screen pixels (some 2, some 3: a dotted, messy edge), so the size is chosen to make it 3 (and 1 for the small one).
function artScale(large) {
  const ratio = window.devicePixelRatio || 1;
  return Math.max(1, Math.round((large ? 2 : 1) * ratio)) / ratio;
}

function charArt(game, index, large, named = true) {
  const sheet = SHEETS[game], scale = artScale(large), rows = Math.ceil(sheet.names.length / 8);
  const art = document.createElement("span");
  art.className = "charart";
  art.style.cssText = !sheet.url ? `width:${48 * scale}px;height:${56 * scale}px` : `width:${48 * scale}px;height:${56 * scale}px;background:url(${sheet.url}) ${-(index % 8) * 48 * scale}px ${-Math.floor(index / 8) * 56 * scale}px / ${8 * 48 * scale}px ${rows * 56 * scale}px no-repeat`;
  if (named) {
    art.setAttribute("role", "img");
    art.setAttribute("aria-label", sheet.names[index]);
  } else art.setAttribute("aria-hidden", "true");   // its name stands beside it: said once, not twice
  return art;
}

// a dropdown with the character chosen on top and the game's characters (grouped when the game has groups) to choose from
function characterPicker(game, chosen, label, onPick) {
  const { names, groups } = SHEETS[game];
  const picker = document.createElement("details");
  picker.className = "picker";
  const summary = document.createElement("summary");
  summary.append(charArt(game, chosen, false, false), label);
  const list = document.createElement("div");
  list.className = "picklist";
  const add = (index) => {
    const button = document.createElement("button");
    button.type = "button";
    button.setAttribute("aria-pressed", String(index === chosen));
    button.append(charArt(game, index, true, false), names[index]);
    button.addEventListener("click", () => onPick(index));
    list.appendChild(button);
  };
  if (groups) {
    for (const [group, from, to] of groups) {
      const heading = document.createElement("h4");
      heading.textContent = group;
      list.appendChild(heading);
      for (let index = from; index < to; index++) add(index);
    }
  } else {
    names.forEach((name, index) => add(index));   // in the game's own order: the position is the number the game keeps for a Tamagotchi
  }
  picker.append(summary, list);
  picker.addEventListener("focusout", (event) => { if (event.relatedTarget && !picker.contains(event.relatedTarget)) picker.open = false; });   // Tab moved on: the list goes
  return picker;
}

// The pretend friends of the P's host: five-letter names for them come from the characters picked here (a name is what the host tells its friends apart by).
function psFiveLetters(name) {
  return String(name).toUpperCase().replace(/[^A-Z]/g, "").padEnd(5, "X").slice(0, 5);
}
// The name the owner typed for a friend (2026-11-28: the friend is kept in the P's friends list under it), up to five letters A-Z; "" = the automatic one.
function loadPsNames() {   // kept in this browser (only a convenience: it starts empty without it)
  try { const v = JSON.parse(localStorage.getItem("psNames") || "[]"); return Array.isArray(v) ? v.slice(0, 3).map(psTypedName) : []; } catch { return []; }
}
function loadIdlName() {
  try { return psTypedName(localStorage.getItem("idlName") || ""); } catch { return ""; }
}
function psTypedName(text) {
  return String(text || "").toUpperCase().replace(/[^A-Z]/g, "").slice(0, 5);
}
function psGuestNames(characters) {   // distinct names even when the same character is picked twice
  const used = new Set();
  return characters.map((index, device) => {
    const typed = psTypedName(state.psNames[device]);
    let name = typed ? typed.padEnd(5, " ").slice(0, 5) : psFiveLetters(PS_ROM_NAMES[index]);
    for (let k = 0; used.has(name); k++) name = name.slice(0, 4) + String.fromCharCode(65 + k);
    used.add(name);
    return name;
  });
}

const NOTES = {
  [GAME_TAMA_GO]: "Choose Game or Visit, pick a Tamagotchi character to link with, press Start link, then go to the stand-by screen on your device (Connection, TAMA-GO, GAME or VISIT).",
  [GAME_PLUS_COLOR]: "Pick a Tamagotchi character to link with, press Start link, then go to the Waiting... screen on your device (Link, Tamagotchi Color).",
  [GAME_ID_L]: "Pick a Tamagotchi character to link with, press Start link, then go to the stand-by screen on your device (Link, iDL, Play).",
};

// One row per pretend Tamagotchi (P's: one to three, the others: one): its number, and a picker for its character.
function renderPanel(game) {
  const { devices, note } = SHEETS[game];
  const holder = $(devices);
  holder.replaceChildren();
  const count = game === GAME_PS ? state.psCount : 1;
  const names = game === GAME_PS ? psGuestNames(state.psSpecies.slice(0, count)) : [];
  for (let device = 0; device < count; device++) {
    const chosen = game === GAME_PLUS_COLOR ? state.species : game === GAME_ID_L ? state.idlSpecies : game === GAME_TAMA_GO ? state.tgSpecies : state.psSpecies[device];
    const row = document.createElement("div");
    row.className = "device";
    const label = document.createElement("b");
    label.textContent = count > 1 ? `Character ${device + 1}` : "Character";
    const text = game === GAME_PS ? `${PS_ROM_NAMES[chosen]} (goes by ${names[device].trim().toLowerCase()})` : SHEETS[game].names[chosen];
    row.append(label, characterPicker(game, chosen, text, (index) => {
      if (game === GAME_PLUS_COLOR) state.species = index; else if (game === GAME_ID_L) state.idlSpecies = index; else if (game === GAME_TAMA_GO) state.tgSpecies = index; else state.psSpecies[device] = index;
      if (!state.partnerRun) $("partnerWindow").hidden = true;
      renderPanel(game);
    }));
    if (game === GAME_PS || game === GAME_ID_L) {   // the name your P's / iD L keeps this friend under in its friends list
      const idl = game === GAME_ID_L;
      const nameBox = document.createElement("label");
      nameBox.className = "psname";
      const input = document.createElement("input");
      input.type = "text";
      input.maxLength = 5;
      input.autocomplete = "off";
      input.spellcheck = false;
      input.placeholder = idl ? "your device's" : psFiveLetters(PS_ROM_NAMES[chosen]);
      input.value = psTypedName(idl ? state.idlName : state.psNames[device]);
      input.title = idl ? "Up to 5 letters (A to Z). Empty: the name your device's own iD L has." : "Up to 5 letters (A to Z). Empty: named after the character.";
      input.setAttribute("aria-description", input.title);   // (a title alone is only there for a mouse)
      input.addEventListener("input", () => {
        const clean = psTypedName(input.value);
        if (input.value !== clean) input.value = clean;
      });
      input.addEventListener("change", () => {
        if (idl) state.idlName = psTypedName(input.value); else state.psNames[device] = psTypedName(input.value);
        try { localStorage.setItem(idl ? "idlName" : "psNames", idl ? state.idlName : JSON.stringify(state.psNames)); } catch { /* not kept: fine */ }
        renderPanel(game);
      });
      nameBox.append("Name ", input);
      row.appendChild(nameBox);
    }
    holder.appendChild(row);
  }
  $(note).textContent = game === GAME_PS
    ? "Choose how many friends and which characters, press Start link, then on your device go to Link, Tama P's, Play, Invite, pick the friends and a game, and press B when it says PRESS B WHEN READY!"
    : NOTES[game];
}

// The AudioContext has to be made (or resumed) inside a click, so it is made when the link starts; the Sound box then only switches the oscillator.
function partnerAudio() {
  if (!$("partnerSound").checked) return null;
  try {
    state.audioContext = state.audioContext || new AudioContext();
    state.audioContext.resume().catch(() => {});
    return state.audioContext;
  } catch { return null; }
}

// One Mute button per pretend device: every device plays its own buzzer (all at once, so a device can be muted); the Sound box is the master switch.
function muteButton(device) {
  const button = document.createElement("button");
  button.type = "button";
  const show = () => { button.textContent = state.muted[device] ? "Unmute" : "Mute"; button.setAttribute("aria-pressed", String(!!state.muted[device])); button.title = state.muted[device] ? "This device is muted" : "Mute this device's sound"; };
  button.addEventListener("click", () => {
    state.muted[device] = !state.muted[device];
    show();
    const p = (state.partners || [])[device];
    if (p && p.running) p.setSound(state.muted[device] ? null : partnerAudio());
  });
  show();
  return button;
}

// The Tama-Go: a pretend one made of the same game file and a copy of the board's save, linked to the board by packets (tamago-link.js).
async function startTamagoLink() {
  const board = state.board;
  const romFile = (state.listing ? state.listing.files : []).find((f) => isPlaying(f) && isTamagoKind(f));
  if (!board || !romFile) { problem("The device has to be playing the Tama-Go or the Friends."); return; }
  const friends = gameKind(romFile) === "friends";
  if (state.tamagoRomPath !== romFile.path) { state.tamagoRom = null; state.tamagoRomPath = romFile.path; }   // (the copy is of the game the board is playing)
  if (!state.tamagoRom) state.tamagoRom = await gameCopy.get(romFile);
  if (!state.tamagoRom) {
    const ok = await busy(`Copying ${baseName(romFile.path)} from the device (once)`, async () => {
      state.tamagoRom = await board.download(romFile.path, (done, total) => progressUi.set(done / total, `${megabytes(done)} of ${megabytes(total)}`));
      await gameCopy.put(romFile, state.tamagoRom);
      return true;
    });
    if (!ok) return;
  }
  let save = null;
  await busy("Copying the Tamagotchi's save from the device", async () => {
    // The device saves once a minute. Now it does so at once, and the other one is your Tamagotchi as it is at this moment. (On the game's start screen it says nothing to
    // this: the last save is the one to take.)
    await state.link.exclusive(async () => { await state.link.write("S\n"); await state.link.waitForLine(/^\[tamago\] (saved|can't write)/, 2500); });
    save = await newestSave(board, romFile.path, (fraction) => progressUi.set(fraction));
    return true;
  });
  const what = friends ? "Friends" : "Tama-Go";
  if (!save) { problem(`There is no save of your ${what} on the card yet, and the other one is made from it. Your device saves every minute: try again in a moment.`); return; }
  const option = document.querySelector(`input[name="${friends ? "fgMode" : "tgMode"}"]:checked`).value;
  const link = state.link, way = wayToTamagoLink(friends, option);
  const run = { stopped: false, stop() { run.stopped = true; link.wake(); } };
  let partner = null, linked = false, outcome = "Stopped.";
  state.partnerRun = run;
  state.leaveLink = () => { if (!link.closed) link.write("Y0\n").catch(() => {}); };
  $("partnerWindow").hidden = true;
  showProgress(null);
  say("Getting ready");
  await busy(null, () => link.exclusive(async () => {
    try {
      partner = await TamagoPartner.create();
      state.partners = [partner];
      const species = !friends && state.tgSpecies ? TAMAGO_CHARACTERS[state.tgSpecies - 1][0] : null;   // the picker's entry 0 is "the same as the board's", then TAMAGO_CHARACTERS in order
      await new Promise((resolve) => setTimeout(resolve));   // (the page can draw before the other one is made)
      const makeReady = () => {
        if (!partner.start(state.tamagoRom, save, species, friends)) throw new Error(`The save of your ${what} could not be read.`);
        if (!partner.toStandBy(option)) throw new Error(partner.usedUp()
          ? "Your Tamagotchi has linked five times since it woke up, and the Friends allows no more than that. It can link again after a night's sleep. The hearts under its clock show how many links it has left."
          : `The other ${what} did not get to its connection screen. It is a copy of your Tamagotchi: is yours asleep, ill or not hatched yet? Look after it and try again.`);
        partner.draw();
      };
      makeReady();
      const index = TAMAGO_CHARACTERS.findIndex((c) => c[0] === partner.species()) + 1;   // (0: not in the list, shown as "?")
      $("partnerWindowName").textContent = friends ? "Tamagotchi Friends" : (TAMAGO_CHARACTERS[index - 1] || [0, `character ${partner.species()}`])[1];
      $("partnerWindowArt").replaceChildren(...(friends ? [] : [charArt(GAME_TAMA_GO, index, true)]));
      $("partnerMuteSlot").replaceChildren();
      $("partnerExtra").replaceChildren();
      partner.canvas = $("partnerScreen");
      partner.draw();
      $("partnerWindow").hidden = false;
      let made = true;
      linked = await runTamagoLink({
        link, partner, log,
        makeReady() { if (made) made = false; else makeReady(); },   // (it was made just now)
        onWaiting(failed) {
          if (failed) log("The link failed.", "err");
          say(failed ? `The link failed. To try again, go to ${way} on your device.` : `Waiting for your device: go to ${way}.`);
        },
        onLinking() { say("Linking"); log("The link has started.", "ok"); },
        stopped: () => run.stopped,
      });
      if (linked) { outcome = "Linked. The other Tamagotchi keeps playing: press Stop to close it."; log("Linked.", "ok"); }
    } catch (error) {
      if (!link.closed) { outcome = `The link failed: ${error.message}`; throw error; }
      outcome = "The device was unplugged.";
    } finally {
      if (partner && !linked) partner.stop();
      state.partnerRun = state.leaveLink = null;
      say(outcome);
      if (!linked) log(outcome);
    }
  }));
  if (linked) playOn([partner]);
  render();
}

// The way to the link screen on the device, in its menus' own words.
const WAY_TO_LINK = {
  [GAME_PLUS_COLOR]: "Link, Tamagotchi Color",
  [GAME_ID_L]: "Link, iDL, Play",
  [GAME_PS]: "Link, Tama P's, Play, Invite, the friends and a game",
};

function say(text) {
  if ($("partnerStatus").textContent !== text) $("partnerStatus").textContent = text;
}

function showProgress(fraction) {   // null: none
  $("partnerProgress").hidden = fraction === null;
  if (fraction !== null) $("partnerProgress").value = Math.round(100 * fraction);
}

// The windows of the other Tamagotchis: screen, picture and name of each. The first one has its place on the page, the P's other friends get a small one each below it.
function makeWindows(game, cast) {
  $("partnerWindowName").textContent = cast[0].title;
  $("partnerWindowArt").replaceChildren(charArt(game, cast[0].character, true));
  $("partnerMuteSlot").replaceChildren(muteButton(0));
  $("partnerWindow").hidden = true;
  $("partnerExtra").replaceChildren(...cast.slice(1).map((who, i) => {
    const box = document.createElement("div");
    box.className = "linkwindow";
    box.hidden = true;
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = 128;
    const text = document.createElement("div"), name = document.createElement("b");
    name.textContent = who.title;
    text.append(name, document.createElement("br"), muteButton(i + 1));
    box.append(canvas, charArt(game, who.character, true), text);
    return box;
  }));
  return [$("partnerWindow"), ...$("partnerExtra").children];
}

// After a link the other Tamagotchis play on (their games go on after the exchange), with nothing connected to them, until Stop or the next link.
function playOn(partners) {
  const run = {
    stop(text = "Stopped.") {
      clearTimeout(timer);
      if (state.partnerRun !== run) return;
      state.partnerRun = null;
      for (const p of partners) { p.stop(); p.draw(); }
      say(text);
      render();
    },
  };
  const timer = setTimeout(() => run.stop(), PLAY_ON_MS);
  state.partnerRun = run;
  render();
}

async function startPartner() {
  if (state.busy) return;
  if (state.partnerRun) state.partnerRun.stop("");   // (the ones of the last link)
  $("multi-message").textContent = "";   // (what kept the last link from working)
  if (state.listing && state.listing.files.some((f) => isPlaying(f) && isTamagoKind(f))) return startTamagoLink();
  const audio = partnerAudio();
  // The pretend Tamagotchi has to play exactly the game file the board is playing (another version of the game cannot link with it).
  const romFile = (state.listing ? state.listing.files : []).find((f) => isPlaying(f));
  const game = romFile ? partnerGameOf(romFile) : undefined;
  if (!state.board || !romFile || game === undefined) { problem("Your device has to be playing Plus Color, iD L, iD L E, P's, Tama-Go or Friends."); return; }
  await copyForLink(romFile);
  if (!state.partnerRom) return;

  // Who comes: the P's have three ready, whatever was picked, as the device decides how many it invites. Those it does not invite never show.
  const names = game === GAME_PS ? psGuestNames(state.psSpecies) : [];
  const cast = game === GAME_PS ? state.psSpecies.map((character, i) => ({ character, place: i, name: names[i], title: `${PS_ROM_NAMES[character]} (${names[i].trim().toLowerCase()})` }))
    : game === GAME_ID_L ? [{ character: state.idlSpecies, name: state.idlName, title: state.idlName ? `${IDL_BY_ID[state.idlSpecies]} (${state.idlName.toLowerCase()})` : IDL_BY_ID[state.idlSpecies] }]
    : [{ character: state.species, title: CHARACTERS[state.species] }];
  const link = state.link, board = new BoardLink(link, game, (line) => log(line, "dev"));
  const run = { stopped: false, stop() { run.stopped = true; link.wake(); } };
  const stopped = () => run.stopped;
  const way = WAY_TO_LINK[game];
  const playSound = (p, i) => { if (!p.sound) p.setSound(audio && !state.muted[i] ? audio : null); };
  let partners = [], onScreen = false, linked = false;
  let outcome = "Stopped.";   // what the window says once the link is over: it stays, so the character does not vanish

  state.partnerRun = run;
  state.leaveLink = () => board.leave();
  const windows = makeWindows(game, cast);
  showProgress(null);
  say("Getting ready");
  await busy(null, () => link.exclusive(async () => {
    try {
      await board.open();
      for (let failed = false; !stopped() && !link.closed; failed = true) {
        partners = await makePartners(game, cast, stopped);
        if (!partners) break;
        state.partners = partners;
        partners.forEach((p, i) => { p.canvas = windows[i].querySelector("canvas"); p.draw(); windows[i].hidden = i > 0 && i >= state.psCount; });
        const waiting = failed ? `The link failed. To try again, go to ${way} on your device.` : `Waiting for your device: go to ${way}.`;
        say(waiting);
        const call = await board.waitForCall({
          stopped,
          pressB: game !== GAME_PS,   // (P's: the owner presses B)
          onScreen(there) {
            onScreen = there;
            say(!there ? waiting : game === GAME_PS ? "Press B on your device." : "Linking");
          },
        });
        if (!call) break;
        onScreen = true;
        log("The link has started.", "ok");
        const result = await board.exchange(partners, call, {
          stopped,
          onStart() { partners.forEach((p, i) => { if (!windows[i].hidden) playSound(p, i); }); },
          onFound(invited) {   // P's: the page shows as many as the device has invited
            partners.forEach((p, i) => {
              windows[i].hidden = !invited.includes(p);
              if (!windows[i].hidden) playSound(p, i);
            });
            partners = invited;
            if (invited.length > state.psCount) {
              state.psCount = invited.length;
              document.querySelector(`input[name="psCount"][value="${state.psCount}"]`).checked = true;
              renderPanel(GAME_PS);
            }
          },
          onProgress(fraction) {
            showProgress(fraction);
            say(`Linking: ${Math.floor(100 * fraction)}%`);
          },
          onLinked() {
            linked = true;
            onScreen = false;
            showProgress(null);
            outcome = partners.length > 1 ? "Linked. The other Tamagotchis keep playing: press Stop to close them." : "Linked. The other Tamagotchi keeps playing: press Stop to close it.";
            say(outcome);
            log("Linked.", "ok");
          },
        });
        for (const p of partners) log(p.timing(), "dev");
        showProgress(null);
        if (result !== "failed") break;
        onScreen = false;
        log("The link failed.", "err");
        say(`The link failed. To try again, go to ${way} on your device.`);
        await board.again();
      }
      if (link.closed && !linked) outcome = "The device was unplugged.";
    } catch (error) {
      if (!link.closed) { outcome = `The link failed: ${error.message}`; throw error; }
      outcome = "The device was unplugged.";
    } finally {
      if (!linked) for (const p of state.partners || []) { p.stop(); p.draw(); }
      state.leaveLink = null;
      await board.close(onScreen && game !== GAME_PS);   // (the page never presses the P's buttons)
      state.partnerRun = null;
      showProgress(null);
      say(outcome);
      log(outcome);
    }
  }));
  if (linked && !run.stopped && !link.closed) playOn(partners);
  else if (linked) { for (const p of partners) { p.stop(); p.draw(); } say("Stopped."); }
  render();
}

// The game file the other Tamagotchi plays: the board's own (it is not part of this page). It is copied from the card once and kept in this browser, so later
// links, reconnects and reloads do not copy it again; Forget the copy when the game on the card changes.
async function copyForLink(romFile) {
  if (state.partnerRomPath !== romFile.path) { state.partnerRom = null; state.partnerRomPath = romFile.path; }   // (a copy of another game: not this one)
  if (!state.partnerRom) state.partnerRom = await gameCopy.get(romFile);
  if (state.partnerRom) return;
  await busy(`Copying ${baseName(romFile.path)} from the device (once)`, async () => {
    state.partnerRom = await state.board.download(romFile.path, (done, total) => progressUi.set(done / total, `${megabytes(done)} of ${megabytes(total)}`));
    await gameCopy.put(romFile, state.partnerRom);
  });
}

// The other Tamagotchis, each on its link screen, where they wait for the board's call (no time passes for them until then). null: stopped meanwhile.
async function makePartners(game, cast, stopped) {
  const partners = [];
  for (const who of cast) {
    await new Promise((resolve) => setTimeout(resolve));   // (each takes a good part of a second: the page can draw in between)
    if (stopped()) return null;
    partners.push(await makePartner(game, who));
  }
  return partners;
}

// From the Tamagotchi saved in the game file, or with the page's own small save when that one does not get to its link screen (an egg, one that has left).
async function makePartner(game, who) {
  for (const starter of [false, true]) {
    const p = await Partner.create();
    p.start(state.partnerRom, game === GAME_PS ? null : who.character, game, { name: who.name, species: game === GAME_PS ? who.character : undefined, place: who.place, starter });
    if (game !== GAME_PLUS_COLOR) p.enterLinkScreen(game);
    if (p.portOpen() && showsWaiting(p.screen())) return p;
  }
  throw new Error("The other Tamagotchi did not get to its link screen. Press Forget game copy (under Trouble?) and try again.");
}

// ---- the page around it ---------------------------------------------------------------------------------------------------------

let connectedHere = false;   // the connection was made from this tab: it is only for linking
// The window of the last link (the other Tamagotchi's screen and name) stays up after a link on purpose; a new connection, a restart into
// another game or a disconnect takes it away: it still showed the iD L's Kuchipatchi on the P's (the owner, 26 November).
function clearLinkWindow() {
  if (state.partnerRun) state.partnerRun.stop();
  for (const p of state.partners || []) { try { p.stop(); } catch (e) { /* already stopped */ } }
  state.partners = null;
  $("partnerWindow").hidden = true;
  $("partnerWindowName").textContent = "";
  $("partnerWindowArt").replaceChildren();
  $("partnerMuteSlot").replaceChildren();
  $("partnerExtra").replaceChildren();
  $("partnerProgress").hidden = true;
  $("partnerStatus").textContent = "";
}

window.addEventListener("tamacube:connected", (event) => {
  clearLinkWindow();
  state.link = event.detail.link;
  state.board = event.detail.board;
  connectedHere = event.detail.where === "multi";
  state.listing = null;   // (its games are read next: until then nothing is said about them)
  state.partnerRom = null;   // (the kept copy is looked up again by file name and size for the game now playing)
  render();
});
window.addEventListener("tamacube:listing", (event) => {
  state.listing = event.detail;
  render();
  refuseUnsupported();
  if (!document.getElementById("panel-multiplayer").hidden) getGameReady();
});

// Connected from this tab, the card read: the game the device plays is copied to this browser now, inside the connection's bar, so Start link
// does not have to (the owner, 26 November). Kept in the browser (gameCopy): the next connection with the same game skips this.
async function copyGame(listing, board, from) {
  if (!listing || !board || board.waitingForRom) return;
  state.listing = listing;   // (isPlaying reads it)
  const romFile = listing.files.find((f) => isPlaying(f));
  if (!romFile || !(partnerGameOf(romFile) !== undefined || isTamagoKind(romFile))) return;   // not a game to link: refused once the list is told
  if (gameReady(romFile)) return makeCharacterArt(romFile, isTamagoKind(romFile) ? state.tamagoRom : state.partnerRom);
  let rom = await gameCopy.get(romFile);
  if (!rom) {
    rom = await board.download(romFile.path, (done, total) => setProgress("", from + (0.98 - from) * done / total));   // (measured: the bar is the bytes copied)
    await gameCopy.put(romFile, rom);
  }
  await makeCharacterArt(romFile, rom);
  if (isTamagoKind(romFile)) {
    state.tamagoRom = rom;
    state.tamagoRomPath = romFile.path;
  } else {
    state.partnerRom = rom;
    state.partnerRomPath = romFile.path;
  }
}
// The pickers' pictures, from the copy just made (or kept): once per game file in this browser, later connections take them from there.
const GAME_OF_KIND = { "plus-color": GAME_PLUS_COLOR, "idl": GAME_ID_L, "ps": GAME_PS, "tamago": GAME_TAMA_GO };
async function makeCharacterArt(romFile, rom) {
  const kind = gameKind(romFile), game = GAME_OF_KIND[kind];
  if (game === undefined || !rom) return;
  const key = gameCopy.key(romFile);
  if (SHEETS[game].url && SHEETS[game].made === key) return;
  try {
    if (kind === "tamago") setProgress("Drawing the characters from your game", 0.98, 0.98);
    const url = await characterSheet(kind, key, rom, SHEETS[game].names.length, (done) => kind === "tamago" && setProgress(`Drawing the characters from your game (${Math.round(done * 100)} %)`, 0.98, 0.98));
    if (SHEETS[game].url) URL.revokeObjectURL(SHEETS[game].url);
    SHEETS[game].url = url;
    SHEETS[game].made = key;
    renderPanel(game);
  } catch (error) {
    log(`The character pictures could not be made from this game file (${error.message}): the names are shown without them.`, "dev");
  }
}

// Is the copy of this game in the page? Start link only runs on it then.
function gameReady(romFile) {
  return isTamagoKind(romFile) ? !!state.tamagoRom && state.tamagoRomPath === romFile.path : !!state.partnerRom && state.partnerRomPath === romFile.path;
}
setAfterConnect((listing, board) => copyGame(listing, board, 0.45));

// Connected from the Home tab and then this tab opened: the game is copied now, in this tab's bar (Start link never has to).
async function getGameReady() {
  if (!state.board || !state.listing || state.busy || state.partnerRun) return;
  const romFile = state.listing.files.find((f) => isPlaying(f));
  if (!romFile || !(partnerGameOf(romFile) !== undefined || isTamagoKind(romFile)) || gameReady(romFile)) return;
  await runJob("Connecting to your device", () => copyGame(state.listing, state.board, 0.02), "multi");
  render();
}
window.addEventListener("tamacube:tab", (event) => { if (event.detail === "multiplayer") getGameReady(); });

// Connected from this tab and the device plays a game that cannot be linked: no point staying connected (the owner, 26 November).
async function refuseUnsupported() {
  if (!connectedHere || !state.board || state.board.waitingForRom || !state.listing || state.listing.answered === false) return;   // (no game list: nothing is known about the game)
  const file = state.listing.files.find((f) => isPlaying(f));
  if (file && (partnerGameOf(file) !== undefined || isTamagoKind(file))) return;
  const name = (file && file.game) || state.listing.nowPlaying || "";
  connectedHere = false;
  await disconnectBoard();
  $("multi-message").textContent = `Not connected: your device is playing an unsupported game${name ? ` (${name})` : ""}. Open one of the games above on it, then connect again.`;
  $("multi-message").className = "error";
}
window.addEventListener("tamacube:disconnected", () => {
  clearLinkWindow();
  $("multi-message").textContent = "";
  state.link = null;
  state.board = null;
  state.listing = null;
  render();
});
window.addEventListener("tamacube:stoplink", () => { if (state.partnerRun) state.partnerRun.stop(); });

// Which game the board is playing decides which pretend Tamagotchi it can link with.
function render() {
  const connected = !!state.link;
  const board = state.board;
  const idle = !state.busy;
  const playingFile = state.listing ? state.listing.files.find((f) => isPlaying(f)) : null;
  const playingGame = board && playingFile ? playingFile.game : null;
  const playingKind = board && playingFile ? gameKind(playingFile) : null;
  const supported = playingGame && (partnerGameOf(playingFile) !== undefined || isTamagoKind(playingFile));
  $("connectivity-hint").hidden = connected;
  $("plusPanel").hidden = playingKind !== "plus-color";
  $("idlPanel").hidden = playingKind !== "idl";
  $("psPanel").hidden = playingKind !== "ps";
  $("tamagoPanel").hidden = playingKind !== "tamago";
  $("friendsPanel").hidden = playingKind !== "friends";
  $("partnerStartBtn").disabled = !(idle && board && board.canManageFiles && state.listing && state.listing.files.some((f) => (partnerGameOf(f) !== undefined || isTamagoKind(f)) && isPlaying(f)));
  $("partnerStopBtn").hidden = !state.partnerRun;
  $("detected").hidden = !connected;
  // The game's name: the board's reading of the file, else the name the board gives what it runs (a game it does not list, the Smart or Pix app).
  const playingName = playingGame || (state.listing && state.listing.nowPlaying) || "";
  $("detected").textContent = !connected ? "" : !board ? "Connected, but the device did not answer." : board.waitingForRom ? "Your device is waiting for a game on its card."
    : !state.listing || state.listing.answered === false ? ""   // connected, its games not read yet: unsupported would be a guess (the owner's screenshot, 26 November)
    : supported ? `Playing ${playingGame}.`
    : `Your device is playing an unsupported game${playingName ? `: ${playingName}` : ""}.`;
  $("linkSection").hidden = !supported || !(playingFile && gameReady(playingFile));   // the link once the game is copied
  window.dispatchEvent(new CustomEvent("tamacube:linkstate", { detail: state.busy }));   // (other Tamagotchis that play on after a link have nothing to do with the device)
}

function wire() {
  [GAME_PLUS_COLOR, GAME_ID_L, GAME_PS, GAME_TAMA_GO].forEach(renderPanel);
  // An open character list closes on a press anywhere else and on Escape (3 December: it stayed open over Start link until a character was picked).
  document.addEventListener("pointerdown", (event) => {
    document.querySelectorAll(".picker[open]").forEach((picker) => { if (!picker.contains(event.target)) picker.open = false; });
  });
  document.addEventListener("keydown", (event) => {
    const picker = event.key === "Escape" && document.querySelector(".picker[open]");
    if (!picker) return;
    picker.open = false;
    picker.querySelector("summary").focus();
  });
  let artRatio = window.devicePixelRatio;
  window.addEventListener("resize", () => {   // zooming the page changes how many screen pixels a picture pixel gets
    if (window.devicePixelRatio === artRatio) return;
    artRatio = window.devicePixelRatio;
    [GAME_PLUS_COLOR, GAME_ID_L, GAME_PS, GAME_TAMA_GO].forEach(renderPanel);
  });
  $("partnerStartBtn").addEventListener("click", startPartner);
  document.querySelectorAll('input[name="psCount"]').forEach((radio) => radio.addEventListener("change", () => { state.psCount = Number(radio.value); renderPanel(GAME_PS); }));
  try { $("partnerSound").checked = localStorage.getItem("partnerSound") !== "off"; } catch { /* storage blocked: default on */ }
  $("partnerSound").addEventListener("change", () => {   // switching it on or off while a link runs takes effect at once
    try { localStorage.setItem("partnerSound", $("partnerSound").checked ? "on" : "off"); } catch { /* ignore */ }
    const audio = $("partnerSound").checked ? partnerAudio() : null;
    (state.partners || []).forEach((p, i) => { if (p.running) p.setSound(audio && !state.muted[i] ? audio : null); });
  });
  $("partnerStopBtn").addEventListener("click", () => state.partnerRun && state.partnerRun.stop());
  $("clearLogBtn").addEventListener("click", () => $("log").replaceChildren());
  $("forgetCopyBtn").addEventListener("click", async () => {
    state.partnerRom = null;
    state.tamagoRom = null;
    await gameCopy.clear();
    log("The kept copy of the game file is gone; the next link copies it again.");
    $("forgetCopyBtn").textContent = "Forgotten";
    setTimeout(() => { $("forgetCopyBtn").textContent = "Forget game copy"; }, 2000);
    render();
    getGameReady();   // copied again at once (the link shows when it is there)
  });
  $("copyLogBtn").addEventListener("click", () => {
    navigator.clipboard.writeText($("log").innerText).then(() => log("Log copied."), () => log("Could not copy the log: select it and copy by hand.", "err"));
  });
  log("Ready.");
}

wire();
render();
