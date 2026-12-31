// The Mods tab, after the firmware's own two (mods.js): the verified mods (mods/verified.json, files beside it) and those the player added, in the same grid. A mod is
// "Tamacube Verified" when the content of its file is on that list, and the list only changes by a pull request one of us has looked at. Any other mod is
// unverified, whatever it calls itself, and asks before it goes onto the device. The device does the rest (firmware card_mods.cpp): whether
// a mod fits its game, how much there is room for, and starting the game again when one was switched.
import { noMods, switched, tellSwitched } from "./mods.js";
import { page, runJob, setProgress } from "./files.js";
import { MODS_MAX, modGames, modPath, modSha, readMod } from "./mod-file.js";

const $ = (id) => document.getElementById(id);
const here = () => !$("panel-mods").hidden;
const PROBLEMS = { 2: "Clashes with a patch or download in this game.", 3: "It would change where the game saves, so it is left out.",
  4: "Not enough room. Switch another mod off first.", 5: "The file on the card is damaged. Remove it and add it again.", 6: "Left out: no copy of your game could be made. Is the card full?" };

const STARTS_AGAIN = "Your game is saved and starts again.";
let verified = [];     // the list on this site
let onCard = null;     // the device's answer (board.js cardMods); null: not asked yet, or a firmware or app without
let opened = "";       // the mod whose window is open
const madeFor = new Map();   // sha -> the games of a mod that is only on the card: its file says it, the device's answer does not
let want = false;      // to be asked as soon as the device is free

const listReady = fetch("mods/verified.json", { cache: "no-store" }).then((r) => (r.ok ? r.json() : [])).then((list) => { verified = list; }).catch(() => {});

function say(text, failed = false) {
  $("more-message").textContent = text;
  $("more-message").className = failed ? "error" : "";
}

async function look() {
  if (!want || !here() || !page.board || page.busy || page.linking) return;
  want = false;
  page.setBusy(true);
  try { onCard = await page.board.cardMods(); } catch { onCard = null; }
  for (const card of onCard || []) {
    if (card.fit === 5 || madeFor.has(card.sha) || verified.some((mod) => mod.sha256 === card.sha)) continue;
    try { madeFor.set(card.sha, readMod(await page.board.download(card.file)).devices); } catch { /* its tile does without */ }
  }
  page.setBusy(false);
}

// One row for each mod: what the site knows about it, and how it stands on the card.
function rows() {
  const all = verified.map((mod) => ({ ...mod, verified: true, card: (onCard || []).find((c) => c.sha === mod.sha256) || null }));
  for (const card of onCard || []) if (!all.some((mod) => mod.card === card)) all.push({ ...card, devices: madeFor.get(card.sha), verified: false, card });
  return all;
}

function stateOf({ card }) {
  if (!page.board || !onCard) return "";
  if (!card) return "";   // the switch says it
  if (card.fit === 5) return PROBLEMS[5];
  if (!card.on) return card.crashed ? "Disabled after a crash, to protect your save." : "";
  if (card.used) return "";
  if (card.fit === 2 && card.clash) return `Clashes with ${card.clash}.`;
  return PROBLEMS[card.fit] || "";
}

const idOf = (mod) => (mod.verified ? mod.sha256 : mod.sha);
const make = (tag, text, name = "") => Object.assign(document.createElement(tag), { textContent: text, className: name });
// The models to pick from: what the page calls them, and the kinds of game a mod file names for them. `pet`, `points`: the firmware's own two work there.
const MODELS = [
  { id: "first", name: "First generation", kinds: [] }, { id: "v3", name: "Connection v3", kinds: [], points: true }, { id: "uratama", name: "Uratama", kinds: [], points: true },
  { id: "tamago", name: "Tama-Go", kinds: [], pet: true, points: true }, { id: "friends", name: "Friends", kinds: [], pet: true, points: true },
  { id: "plus-color", name: "Plus Color", kinds: ["plus-color"], pet: true, points: true }, { id: "hexa", name: "Hexagontchi", kinds: ["plus-color-hexa"], pet: true, points: true },
  { id: "id", name: "iD", kinds: ["id", "id-melody"], points: true }, { id: "idl", name: "iD L", kinds: ["idl", "idl-15", "idl-spacey"], points: true },
  { id: "ps", name: "P's", kinds: ["ps"], points: true }, { id: "4u", name: "4U", kinds: ["4u-plain"], points: true }, { id: "4u-plus", name: "4U+", kinds: ["4u"], points: true },
  { id: "mix", name: "m!x", kinds: ["mix"], points: true }, { id: "meets", name: "Meets", kinds: ["meets"], pet: true, points: true }, { id: "on", name: "On", kinds: ["meets"], pet: true, points: true },
  { id: "some", name: "Some", kinds: ["meets"], pet: true, points: true }, { id: "smart", name: "Smart", kinds: [], points: true }, { id: "pix", name: "Pix", kinds: [], points: true },
];

function pictureOf(mod, text = "") {
  if (!mod.picture) return null;
  const img = document.createElement("img");
  return Object.assign(img, { src: `mods/${encodeURIComponent(mod.picture)}`, alt: text, width: 512, height: 512 });
}

function show() {
  const able = !!page.board && !!onCard, idle = able && !page.busy && !page.linking;
  $("more-hint").hidden = able || !page.board || want || page.busy || noMods();   // (then the page says to update)
  $("more-hint").textContent = "To add more mods, play a color game or a Meets, On or Some on your device.";
  tickPlaying();
  $("mod-add").hidden = !page.board || noMods();
  $("mod-add").disabled = !idle;
  const list = $("more-list");
  if (page.busy && list.childElementCount && able) {   // working: the tiles stay, out of use
    list.querySelectorAll("input").forEach((control) => { control.disabled = true; });
    const tile = [...list.children].find((t) => t.dataset.mod === switched.mod);
    if (tile) tile.lastElementChild.textContent = switched.text;
    $("mod-remove").disabled = true;
    return;
  }
  const at = list.contains(document.activeElement) ? [document.activeElement.closest(".mod").dataset.mod, document.activeElement.tagName] : null;
  list.replaceChildren(...rows().map((mod) => {
    const tile = make("article", "", "mod"), open = make("button", "", "mod-open"), name = make("div", "", "mod-name"), label = make("label", "", "switch"), box = document.createElement("input");
    tile.dataset.mod = idOf(mod);
    open.type = "button";
    open.setAttribute("aria-label", `About ${mod.name}`);
    open.append(pictureOf(mod) || "No picture");
    open.addEventListener("click", () => openMod(mod));
    Object.assign(box, { type: "checkbox", checked: !!mod.card?.on, disabled: !idle || mod.card?.fit === 5 });
    box.setAttribute("role", "switch");
    box.setAttribute("aria-label", `Install ${mod.name}`);
    box.addEventListener("change", () => switchMod(mod, box.checked));
    label.append(box);
    name.append(make("h3", mod.name), label);
    tile.append(open, name, make("p", mod.about || ""), make("p", mod.verified ? "Tamacube Verified" : "Unverified", "quiet"), make("p", [switched.mod === idOf(mod) && mod.card ? switched.text : "", stateOf(mod)].filter(Boolean).join(" ")));
    return tile;
  }));
  if (at) [...list.children].find((tile) => tile.dataset.mod === at[0])?.querySelector(at[1] === "INPUT" ? "input" : ".mod-open").focus();   // (made anew: the keyboard stays where it was)
  filter();
  if (opened) {   // its window: what stands there now
    const mod = rows().find((m) => idOf(m) === opened);
    if (mod) fillMod(mod); else $("mod-dialog").close();
  }
}

// ---- the models: any number of them, kept in this browser. A mod shows when it works with one of them; none picked: every mod. ----
let picked = [];
try { picked = JSON.parse(localStorage.getItem("modModels") || "[]"); } catch { /* storage blocked: all of them */ }
picked = MODELS.filter((model) => Array.isArray(picked) && picked.includes(model.id));

function filter() {
  const works = (test) => !picked.length || picked.some(test), all = rows();
  $("tile-pet").hidden = !works((model) => model.pet);
  $("tile-ezgotchi").hidden = !works((model) => model.points);
  [...$("more-list").children].forEach((tile, i) => { const kinds = all[i].devices; tile.hidden = !!kinds && !works((model) => model.kinds.some((kind) => kinds.includes(kind))); });   // (Replay works with every one)
  $("models-picked").textContent = !picked.length ? "All models" : picked.length < 4 ? picked.map((model) => model.name).join(", ") : `${picked.length} models`;
  $("models-all").hidden = !picked.length;
}
// Connecting ticks the model being played, and another one when the game changes, as long as the player has picked nothing: that is neither kept nor
// put in the place of their own choice, and it goes with the device.
let ticked = "", own = picked.length > 0;
function tickPlaying() {
  const playing = page.board ? page.playing : "";
  if (own || playing === ticked || (page.board && !playing)) return;   // (still reading which games there are)
  ticked = playing;
  const family = page.board ? page.playingFamily.toLowerCase() : "", id = playing === "e0c6" ? "first" : playing;
  const model = playing && (playing === "meets" ? MODELS.find((m) => m.id === family) || MODELS.find((m) => m.id === "meets")
    : MODELS.find((m) => m.kinds.includes(playing)) || MODELS.find((m) => m.id === id));
  setPicked(model ? [model] : []);
}
function setPicked(models) {
  picked = models;
  $("models-boxes").querySelectorAll("input").forEach((box, i) => { box.checked = picked.includes(MODELS[i]); });
  filter();
}
function pick(models) {
  own = true;
  setPicked(models);
  try { localStorage.setItem("modModels", JSON.stringify(picked.map((model) => model.id))); } catch { /* not kept: fine */ }
}
$("models-boxes").append(...MODELS.map((model) => {
  const label = document.createElement("label"), box = Object.assign(document.createElement("input"), { type: "checkbox", checked: picked.includes(model) });
  box.addEventListener("change", () => pick(MODELS.filter((m) => (m === model ? box.checked : picked.includes(m)))));
  label.append(box, model.name);
  return label;
}));
function openModels(on) {
  $("models-list").hidden = !on;
  $("models-picked").setAttribute("aria-expanded", String(on));
}
$("models-picked").addEventListener("click", () => openModels($("models-list").hidden));
$("models-all").addEventListener("click", () => { pick([]); openModels(false); $("models-picked").focus(); });

// ---- a mod's window: its picture, who made it and which games it is for ------------------------------------------------------------------
function openWindow(title, ...body) {
  $("mod-title").textContent = title;
  $("mod-body").replaceChildren(...body);
  $("mod-remove").hidden = true;
  if (!$("mod-dialog").open) $("mod-dialog").showModal();
}
function fillMod(mod) {
  const ours = mod.verified && mod.author === "Tamacube";   // as the windows of the three in the firmware: "Tamacube Verified" says it
  openWindow(mod.name, ...[pictureOf(mod, `${mod.name} in the game`), mod.about && make("p", mod.about.replace(/[^.!?]$/, "$&.")), !ours && mod.author && make("p", `By ${mod.author}.`, "quiet"), mod.devices && make("p", `For ${modGames(mod.devices)}.`, "quiet"),
    make("p", mod.verified ? "Tamacube Verified" : "Unverified", "quiet"), stateOf(mod) && make("p", stateOf(mod))].filter(Boolean));
  if (!ours && mod.version) $("mod-title").append(" ", make("span", `Version ${mod.version}`, "quiet"));
  $("mod-remove").hidden = !mod.card;
  $("mod-remove").disabled = !page.board || !onCard || page.busy || page.linking;
  $("mod-remove").onclick = () => { $("mod-dialog").close(); removeMod(mod); };
}
function openMod(mod) { opened = idOf(mod); fillMod(mod); }
for (const tile of [$("tile-pet"), $("tile-ezgotchi"), $("tile-replay")]) {
  tile.querySelector(".mod-open").addEventListener("click", () => openWindow(tile.querySelector("h3").textContent, tile.querySelector("template").content.cloneNode(true)));
}
$("mod-close").addEventListener("click", () => $("mod-dialog").close());
$("mod-dialog").addEventListener("close", () => { opened = ""; });

// Switches the mod whose content is `sha`, and starts the game again if it is one for it.
async function useMod(sha, on) {
  const card = (await cardMods()).find((c) => c.sha === sha);
  if (!card) throw new Error("The mod did not arrive on the card. Try again.");
  if (card.on !== on) {
    const said = await page.board.switchCardMod(card.id, on);
    if (said !== true) throw new Error(said);
  }
  onCard = await cardMods();
}
async function cardMods() {
  const mods = await page.board.cardMods();
  if (!mods) throw new Error("The device did not answer. Try again.");
  return mods;
}
async function startAgain() {
  if (await page.board.restartForMods()) say(STARTS_AGAIN);
}

async function putOn(data, name) {
  const path = modPath(name), there = onCard.find((c) => c.file.toLowerCase() === path.toLowerCase());
  if (!there && onCard.length >= MODS_MAX) throw new Error(`At most ${MODS_MAX} mods fit on the card. Remove one first.`);
  await page.board.upload(path, data, (done, total) => setProgress("Installing...", done / total));
}

function job(text, run) {
  say("");
  let failed = null;
  runJob(text, async () => {
    try { await run(); } catch (error) {
      failed = error.message || String(error);
      tellSwitched();
      if (page.board) onCard = await page.board.cardMods().catch(() => onCard) || onCard;
      return false;
    }
  }, "mods").then(() => { if (failed) say(failed, true); show(); });
}

function switchMod(mod, on) {
  tellSwitched(idOf(mod), on);
  job(on ? "Installing" : "Switching off", async () => {
    if (on && !mod.card) {
      const answer = await fetch(`mods/${encodeURIComponent(mod.file)}`, { cache: "no-store" });
      const data = answer.ok ? new Uint8Array(await answer.arrayBuffer()) : null;
      if (!data || await modSha(data) !== mod.sha256) throw new Error("This mod could not be downloaded. Try again later.");
      await putOn(data, mod.name);
    }
    await useMod(idOf(mod), on);
    await startAgain();
    tellSwitched(idOf(mod), on, true);
  });
}

function removeMod(mod) {
  if (!confirm(`Remove ${mod.name} from your device?`)) return;
  tellSwitched();
  job("Removing", async () => {
    if (mod.card.on) await useMod(mod.card.sha, false);
    await page.board.remove(mod.card.file);
    onCard = await cardMods();
    await startAgain();
  });
}

async function addFile(file) {
  let data, mod, sha;
  try {
    data = new Uint8Array(await file.arrayBuffer());
    mod = readMod(data);
    sha = await modSha(data);
    await listReady;
  } catch (error) { say(error.message || String(error), true); return; }
  if (!page.board || !onCard || page.busy) return;
  const known = verified.some((v) => v.sha256 === sha), path = modPath(mod.name).toLowerCase();
  if (!known && !confirm(`${mod.name}, by ${mod.author}\n\nTamacube hasn't tested this mod. It could cause problems with your game.\n\nInstall it anyway?`)) { say("Nothing was installed."); return; }
  const there = onCard.find((c) => c.file.toLowerCase() === path);
  if (there && there.sha !== sha && !confirm(`${mod.name} is already on your device. Replace it?`)) { say("Nothing was installed."); return; }
  madeFor.set(sha, mod.devices);
  if (picked.length && !picked.some((model) => model.kinds.some((kind) => mod.devices.includes(kind)))) pick([]);   // or its tile would not be there
  tellSwitched(sha, true);
  job("Installing", async () => {
    if (there?.sha !== sha) await putOn(data, mod.name);
    await useMod(sha, true);
    await startAgain();
    tellSwitched(sha, true, true);
  });
}

$("mod-add").addEventListener("click", () => $("mod-file").click());
$("mod-file").addEventListener("change", () => {
  const [file] = $("mod-file").files;
  $("mod-file").value = "";
  if (file) addFile(file);
});
window.addEventListener("tamacube:state", () => { show(); if (want) setTimeout(look); });
window.addEventListener("tamacube:listing", () => { if ($("more-message").textContent === STARTS_AGAIN) say(""); want = true; look(); });   // (it has started again)
window.addEventListener("tamacube:tab", (event) => { if (event.detail === "mods") { want = true; look(); } });
window.addEventListener("tamacube:disconnected", () => { onCard = null; want = false; say(""); own = own && picked.length > 0; if (own) ticked = ""; show(); });
listReady.then(show);
