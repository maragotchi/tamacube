// "Load DLC": connects to the device, asks which Tamagotchi the downloads are for (the one being played is picked to start with, but any can
// be: the owner, 30 November) and puts them on the card where that game's download menu looks (firmware dlc.cpp / dlc_menu.cpp). The sorting is tools/dlc_card.py's, done here in the browser: each download's record says what it is
// (a meal, a snack, a game ...) and goes into that category's folder, and the card's names.txt gets its name. Tama-Go figures (.bin) go to
// /figures. A file already on the card with the same size is not sent again.
import { page, cardEntries, refreshCard, runJob, setProgress } from "./files.js";
import { crc32 } from "./checksums.js";
import { declaredLength, extract, isPierceChip, isRecord, isSmartCard } from "./dlc-files.js";

const $ = (id) => document.getElementById(id);
const state = { listing: null, game: null, playing: null, picked: false, plan: null, version: null };   // picked: the owner chose the Tamagotchi by hand; version: of the P's, for its English patch ("F1" / "F2")

// ---- which game, and where its downloads go -------------------------------------------------------------------------------------------
// By the board's profile of the running ROM (the "[device]" of its game list), as the firmware picks the folder (game.cpp gameIsIdl ...).
// what: the files it takes, for the page; asIs: copied as they are (no record inside to sort by); also: pictures with a download inside,
// where the board takes the download alone (the 4U's): only that goes to the card; text: records that go round as .txt.
const GAMES = {
  ps: { name: "P's", folder: "/dlc", ext: ".jpg", chip: ".bin", what: "P's downloads and VDP pierces (.jpg), Deco Pierces (.bin)" },
  idl: { name: "iD L", folder: "/dlc_idl", ext: ".jpg", what: "iD L downloads (.jpg)" },
  id: { name: "iD", folder: "/dlc_id", ext: ".jpg", what: "iD downloads (.jpg)" },
  "4u": { name: "4U", folder: "/dlc_4u", ext: ".bin", also: [".jpg", ".png"], what: "4U and 4U+ downloads (.jpg or .bin)" },
  mix: { name: "m!x", folder: "/dlc_mix", ext: ".jpg", text: ".txt", what: "m!x downloads (.jpg or .txt)" },
  meets: { name: "Meets, On and Some", folder: "/dlc_meets", ext: ".jpg", text: ".txt", what: "Meets, On and Some downloads (.txt or .jpg)" },
  figures: { name: "Tama-Go", folder: "/figures", ext: ".bin", what: "Tama-Go figures (.bin)", asIs: true },
  smart: { name: "Smart", folder: "/dlc_smart", ext: ".bin", what: "TamaSma Cards (.bin)", asIs: true },
};
function gameOf(device) {
  if (!device) return null;
  if (device === "ps") return "ps";
  if (device.startsWith("idl")) return "idl";
  if (device === "id" || device === "id-melody") return "id";
  if (device.startsWith("4u")) return "4u";
  if (device === "mix" || device === "meets") return device;
  if (device === "tamago") return "figures";
  return null;
}

function smartCardName(entry) {
  let name = entry.replace(/\.bin$/i, "").replace(/^TamaSmaCard[_ ]*/i, "").replace(/[_ ]*English(V\d+)?$/i, "").replace(/_/g, " ");
  name = name.replace(/([a-z0-9])(?=[A-Z])/g, "$1 ").replace(/([A-Z])(?=[A-Z][a-z])/g, "$1 ");
  name = name.replace(/[^A-Za-z0-9 '&+.-]/g, "").replace(/\s+/g, " ").trim();
  return name.slice(0, 40).trim() || "Card";
}

// ---- reading a download (tools/dlc_card.py) -----------------------------------------------------------------------------------------
const CATEGORY = { "81,02": "Meals", "81,0d": "Snacks", "81,33": "Clothing", "81,34": "Accessories", "81,35": "Accessories", "81,2a": "Items",
  "81,1f": "Wallpapers", "94,47": "Destinations" };
const IDL_CATEGORY = { "81,02,1": "Meals", "81,0c,2": "Snacks", "81,0d,2": "Snacks", "81,1f,0": "Wallpapers", "81,29,0": "Seeds", "81,29,2": "Daily Items",
  "81,2a,1": "Items", "81,33,0": "Clothing", "81,34,0": "Accessories", "81,35,0": "Accessories", "94,47,2": "Destinations", "94,5b,1": "Games",
  "81,51,1": "Letters" };
const ID_CATEGORY = { "01,01,1": "Meals", "01,01,3": "Snacks", "01,04,1": "Toys", "01,06,0": "Letters", "01,07,0": "Interior", "01,02,0": "Accessories",
  "02,03,1": "Outfits", "02,03,2": "Backdrops" };
const FOURU_CATEGORY = { "81,01,1": "Meals", "81,02,1": "Meals", "81,01,2": "Snacks", "81,0d,2": "Snacks", "81,1f,0": "Interior", "81,33,0": "Clothes",
  "81,34,0": "Accessories", "81,35,0": "Accessories", "94,5b,1": "Game Center", "94,5b,2": "Door Icon", "94,47,2": "Door Icon", "94,48,3": "Characters" };
// The m!x, the Meets, the On and the Some: the second byte of the type says what it is; which foods are sold and which go in the fridge is
// the board's to tell (firmware dlc.cpp shopStoreFor).
const SHOP_CATEGORY = { "81,02": "Accessories", "81,07": "Rooms", "81,08": "Destinations" };
const hasShops = (game) => game === "mix" || game === "meets";
const FOURU_RECORD_NAME = { "ローラっちコーデ": "Rolatchi Coordinate", "ティータイム": "Tea Time", "ハロウィンナイト": "Halloween Night",
  "ポップコーン": "Popcorn", "はいチーズ★": "Say Cheese", "ゆめのマイホーム": "Dream My Home" };

const hex = (n) => n.toString(16).padStart(2, "0");
const key2 = (a, b) => `${hex(a)},${hex(b)}`;
const key3 = (a, b, c) => `${hex(a)},${hex(b)},${c}`;

function recordId(r) {
  let s = "";
  for (let i = 0x34; i < 0x48 && r[i]; i++) s += String.fromCharCode(r[i]);
  return s;
}
function fouruItemNumber(r) {
  const m = recordId(r).match(/\d{2,}/);
  return m && Number(m[0]) <= 0xffff ? Number(m[0]) : null;
}
function fouruLabel(r, fileStem) {
  const rid = recordId(r);
  let own = new TextDecoder("utf-16be").decode(r.subarray(0x06, 0x34)).split("\0")[0].trim();
  own = own.replace(/^DL_T4UA_/, "").replace(/\.jpg$/i, "");
  if (FOURU_RECORD_NAME[own]) return FOURU_RECORD_NAME[own];
  return rid && /^[ -~]+$/.test(rid) ? rid : fileStem;
}
// "Meals", "Games" ... , "pierce" for a part of a VDP pierce, or null when the game has no known store for it.
function kindOf(r, game) {
  const typ = r[0x4e], cat = r[0x50], flag = r[0x51];
  if (game === "idl") return IDL_CATEGORY[key3(typ, cat, flag)] || null;
  if (game === "id") {
    if (typ === 0x14 && r[0x4f] === 0x02 && flag === 0x00) return r.length <= 0x64 ? null : r[0x64] === 0x37 ? "Games" : "Destinations";
    return ID_CATEGORY[key3(typ, r[0x4f], flag)] || null;
  }
  if (game === "4u") {
    const number = fouruItemNumber(r);
    const within = number === null ? -1 : number % 1000;
    if (typ === 0x81 && cat === 0x2a && flag === 1) {
      if (number === null) return null;
      return within >= 601 && within <= 749 ? "Coupon" : within >= 801 && within <= 949 ? "Decorations" : "TamaDepa";
    }
    if (typ === 0x81 && cat === 0x29 && flag === 0) return within >= 301 && within <= 449 ? "Bingo" : within >= 601 && within <= 749 ? "Gashapon" : null;
    return FOURU_CATEGORY[key3(typ, cat, flag)] || null;
  }
  if (hasShops(game)) {
    if (typ === 0x94 && r[0x4f] === 0x02) return flag === 1 ? "Games" : flag === 2 ? "Destinations" : null;
    if (typ === 0x81 && r[0x4f] === 0x01) {
      if (cat === 0x01) return flag === 2 ? "Snacks" : "Meals";
      return cat === 0x02 && flag === 1 ? "Meals" : cat === 0x0d && flag === 2 ? "Snacks" : null;
    }
    if (typ === 0x81 && r[0x4f] === 0x04) return flag === 1 ? "Items" : null;
    return SHOP_CATEGORY[key2(typ, r[0x4f])] || null;
  }
  if (typ === 0x94 && cat === 0x5b) return flag === 1 ? "Games" : "pierce";
  if (typ === 0x81 && cat === 0x29) return recordId(r).startsWith("idn_rec") ? "Recipes" : "pierce";
  if (typ === 0x81 && cat === 0x52) return flag === 3 ? "Stamp Cards" : null;
  return CATEGORY[key2(typ, cat)] || null;
}
// 'Anniversary_Change!.bin' -> 'Anniversary Change!': the device's list shows plain letters only, and names of up to 55 with the ".bin".
function pierceChipName(entry) {
  return safe(entry.replace(/\.[^.]+$/, "").replace(/_/g, " ").replace(/[^ -~]/g, "").replace(/\s+/g, " ").trim()).slice(0, 44).trim() || "Deco Pierce";
}
const safe = (name) => name.replace(/[<>:"/\\|?*]/g, "").replace(/^[ .]+|[ .]+$/g, "");
function packName(folder) {   // 'aikatsu-dream-academy-vdp-plus' -> 'Aikatsu Dream Academy'
  let name = folder.replace(/\(\d+\)$/, "").replace(/[- ]?vdp\+?(-plus)?(-r\d+|-v\d+)?\s*$/i, "");
  if (name === name.toLowerCase()) name = name.replace(/-/g, " ").replace(/\b\w/g, (c) => c.toUpperCase());
  return safe(name) || safe(folder);
}
// The P's English patch (and the one that restores Japanese) comes once for each of the toy's two firmware versions; the name inside
// the record says which: "DL_iDNA_EP001-F1.jpg" (Yumemitchi) or "...-F2.jpg" (Kiraritchi). Null: not such a patch.
function patchVersion(r) {
  const m = new TextDecoder("utf-16be").decode(r.subarray(0x06, 0x34)).split("\0")[0].match(/^DL_iDNA_[ER]P\d+-(F[12])\.jpg$/);
  return m ? m[1] : null;
}
// The model a download was made for (bytes 0x4C and 0x4D), as the board checks it (firmware dlc.cpp madeForAnother): the iD L's and the P's
// foods, toys and pictures work on both, but a program of the one stops the other's game, because it calls its own firmware's routines by
// address. Games made over for the P's by hand still have the iD L's number, so there the calls decide: a P's program never calls
// the iD L's routines, an iD L program may call further up as well, and one that calls neither runs on both.
const MODEL = { "2d,c0": "idl", "8d,c0": "ps", "01,01": "4u", "02,01": "mix", "03,01": "meets" };
const MODEL_NAME = { idl: "for the iD L", ps: "for the P's", "4u": "for the 4U", mix: "for the m!x", meets: "for the Meets and On" };
function routinesCalled(r) {   // "idl", "ps", or null for neither
  const word = (at) => r[at] | (r[at + 1] << 8);
  let maker = r[0x50] === 0x5b && r[0x51] === 0x02 ? "ps" : null;   // a Deco Pierce: the P's alone has one
  for (let at = 0x60; at + 6 <= r.length; at += 2) {
    const high = word(at), low = word(at + 2), call = word(at + 4);
    if (high >> 13 !== 6 || low >> 13 !== 6 || call >> 9 !== 0x0e) continue;
    const to = (at + 4 + (((high >> 3) & 0x3ff) * 0x400000 + ((low & 0x1fff) << 9) + ((call & 0xff) << 1))) % 0x100000000;
    if (to >= 0x400100 && to < 0x400c00) return "idl";
    if (to >= 0x400c00 && to < 0x402000) maker = "ps";
  }
  return maker;
}
// Null when it is for this game, or its model is not known.
function madeForAnother(r, game) {
  const model = MODEL[key2(r[0x4c], r[0x4d])];
  if (!model) return null;
  if (game === "4u") return model === "4u" ? null : MODEL_NAME[model];
  if (hasShops(game)) {   // each other's things, but not each other's programs
    if (!hasShops(model)) return MODEL_NAME[model];
    return model !== game && (r[0x4e] === 0x94 || r[0x4f] === 0x08) ? MODEL_NAME[model] : null;
  }
  if (game !== "ps" && game !== "idl") return null;
  if (model === "4u" || hasShops(model)) return MODEL_NAME[model];
  if (game === "idl" && model === "ps" && r[0x4e] === 0x81 && r[0x50] === 0x29) return MODEL_NAME.ps;   // a recipe: seeds have the same numbers
  if (r[0x4e] !== 0x94) return null;
  const maker = routinesCalled(r);
  return !maker || maker === game ? null : MODEL_NAME[maker];
}
// "fi00011_1-autumn-sports-bonus-item.jpg" -> "Autumn Sports Bonus Item"
function pictureLabel(stem) {
  const name = stem.replace(/^[a-z]{2}\d{4,}_\d+[- _]*/i, "").replace(/[-_]+/g, " ").replace(/\s+/g, " ").trim() || stem;
  return safe(name.replace(/(^|[ (])([a-z])/g, (all, before, letter) => before + letter.toUpperCase())).slice(0, 46).trim();
}
// These go round under numbers ("tg18_gh15020_1.txt"): their English names by the record's id, made for this page (dlc-names.json).
let shopNames = null;
async function readShopNames() {
  if (!shopNames) shopNames = await fetch(new URL("./dlc-names.json", import.meta.url)).then((r) => (r.ok ? r.json() : {})).catch(() => null);
  return shopNames || {};
}
const isDestination = (r) => r[0x4e] === 0x94 && r[0x50] === 0x5b && r[0x51] !== 1;   // a P's door-icon download
const sameRecord = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

// [{file, card, kind, version, name: its line of the names file}], and what was left out.
async function plan(files, game) {
  const g = GAMES[game];
  const out = [], seen = new Map(), taken = new Set(), items = [];
  const leftOut = { "no known store": 0, damaged: 0, duplicate: 0 };
  const rel = (f) => f.webkitRelativePath || f.name;
  const english = hasShops(game) ? await readShopNames() : {};
  const sorted = [...files].sort((a, b) => rel(a).localeCompare(rel(b)));
  for (let i = 0; i < sorted.length; i++) {
    const file = sorted[i];
    const parts = rel(file).split("/");
    const entry = parts[parts.length - 1];
    const isChip = !!g.chip && entry.toLowerCase().endsWith(g.chip);
    const isPicture = !!g.also && g.also.some((ext) => entry.toLowerCase().endsWith(ext));
    const isText = !!g.text && entry.toLowerCase().endsWith(g.text);
    if ((!entry.toLowerCase().endsWith(g.ext) && !isChip && !isPicture && !isText) || entry.startsWith("_")) continue;
    if (isChip) {   // a Deco Pierce's chip is copied as it is
      if (await isPierceChip(file)) {
        const stem = pierceChipName(entry);
        let label = stem;
        for (let n = 2; taken.has(`Deco Pierces\n${label.toLowerCase()}`); n++) label = `${stem} ${n}`;   // two files with one name
        taken.add(`Deco Pierces\n${label.toLowerCase()}`);
        out.push({ file, card: `${g.folder}/Deco Pierces/${label}.bin`, kind: "Deco Pierces" });
      } else leftOut["not a Deco Pierce"] = (leftOut["not a Deco Pierce"] || 0) + 1;
      continue;
    }
    if (i % 25 === 0) setProgress("Sorting your downloads", 0.05 + 0.25 * (i / sorted.length), 0.3);
    if (game === "figures") {   // a figure is copied as it is
      out.push({ file, card: `${g.folder}/${safe(entry)}` });
      continue;
    }
    if (game === "smart") {   // and so is a TamaSma Card, under its tidied name
      if (await isSmartCard(file)) out.push({ file, card: `${g.folder}/${smartCardName(entry)}.bin` });
      else leftOut["not a TamaSma Card"] = (leftOut["not a TamaSma Card"] || 0) + 1;
      continue;
    }
    const folder = parts.slice(0, -1).join("/");   // the folder it is in ("" for files picked one by one)
    const data = new Uint8Array(await file.arrayBuffer());
    if (isText && !isRecord(data)) continue;   // just a text, or a character's
    const record = extract(data);
    if (!record) {
      if (!isPicture) leftOut.damaged++;   // (a picture without a download in it is just a picture)
      continue;
    }
    // The VDP+ pierce parts (id "DecoPierceLoader...") are the P's alone: their record types read as Seeds on the iD L (27 November).
    if (game !== "ps" && recordId(record).startsWith("DecoPierce")) { leftOut["for the P's"] = (leftOut["for the P's"] || 0) + 1; continue; }
    const other = madeForAnother(record, game);
    if (other) { leftOut[other] = (leftOut[other] || 0) + 1; continue; }
    const version = game === "ps" ? patchVersion(record) : null;
    const kind = version ? "Destinations" : kindOf(record, game);
    if (!kind) { leftOut["no known store"]++; continue; }
    const crc = crc32(record.subarray(0, declaredLength(record) || record.length)) >>> 0;   // over the length it states, as the device does (a few homemade ones state 2 bytes too few)
    // (a pierce is a duplicate only as a whole, below: two of them may share a recipe)
    if ((seen.get(crc) || []).some((it) => sameRecord(it.record, record) && (kind !== "pierce" || it.folder === folder))) { leftOut.duplicate++; continue; }
    seen.set(crc, (seen.get(crc) || []).concat([{ record, folder }]));
    items.push(isPicture ? { file: new File([record], entry.slice(0, -4) + g.ext), entry: entry.slice(0, -4) + g.ext, folder, record, kind, version, crc, picture: true }
                         : { file, entry, folder, record, kind, version, crc });
  }
  // A pierce is one destination with its recipes: what is in one folder, wherever that folder is, or, where a folder holds several of them
  // (or the files were picked one by one), the files with one name before their "1-3", "2-3", "3-3". Until 25 December the folder inside the
  // chosen one counted: from a folder of pierces, each in its own folder, the destinations and the recipes came out apart. The P's English
  // patch is four programs a version, each run by itself from the door icon: destinations, not a pierce (8 December).
  const destinationsIn = new Map(), pierces = new Map(), known = new Set();
  const parts = items.filter((it) => it.kind === "pierce");
  for (const { folder, record } of parts) if (isDestination(record)) destinationsIn.set(folder, (destinationsIn.get(folder) || 0) + 1);
  for (const it of parts) {
    const name = it.folder.split("/").pop(), stem = safe(it.entry.slice(0, -4)), base = stem.replace(/[-_ ]*\d-\d$/, "") || stem;
    const whole = destinationsIn.get(it.folder) === 1 && (it.folder.includes("/") || /vdp|pierce/i.test(name));   // (not "Downloads", with one pierce in it)
    const key = whole ? it.folder : `${it.folder}\n${base}`;
    if (!pierces.has(key)) pierces.set(key, { name: packName(whole ? name : base), parts: [] });
    pierces.get(key).parts.push(it);
  }
  for (const { name, parts } of pierces.values()) {
    const content = parts.map((it) => it.crc).sort().join();
    if (known.has(content)) {
      leftOut.duplicate += parts.length;
      for (const it of parts) it.kind = null;
      continue;
    }
    known.add(content);
    let pack = name;
    for (let n = 2; taken.has(`pierce\n${pack.toLowerCase()}`); n++) pack = `${name} ${n}`;   // two pierces with one name
    taken.add(`pierce\n${pack.toLowerCase()}`);
    for (const it of parts) it.pack = pack;
  }
  for (const it of items) {
    const { file, entry, record, kind, version, crc, pack } = it;
    if (!kind) continue;
    let stem = safe(entry.slice(0, -4));
    if (it.picture) stem = pictureLabel(stem);
    else if (hasShops(game)) stem = english[recordId(record)] || stem;
    else if (game === "4u") stem = safe(fouruLabel(record, stem));
    let card, label;
    if (kind === "pierce") {
      card = `${g.folder}/VDP Pierces/${pack}/${safe(entry)}`;
      const part = stem.match(/(\d-\d)$/);
      label = part ? `${pack} ${part[1]}` : pack;
    } else {
      label = stem;
      for (let n = 2; taken.has(`${kind}\n${label.toLowerCase()}`); n++) label = `${stem} ${n}`;   // two items with one name
      taken.add(`${kind}\n${label.toLowerCase()}`);
      card = `${g.folder}/${kind}/${label}${entry.slice(-4).toLowerCase()}`;
    }
    out.push({ file, card, kind, version, name: `${crc.toString(16).padStart(8, "0")}\t${label}` });
  }
  return { files: out, leftOut };
}

// A patch for both versions of the P's among what was chosen: the page asks which one, and only that version's files go to the card
// (the other version's patch refuses to run there, so its files would only be in the way on the device; the owner, 8 December).
const asksVersion = (p) => new Set(p.files.map((f) => f.version).filter(Boolean)).size > 1;
function toSend(p) {
  return asksVersion(p) ? p.files.filter((f) => !f.version || f.version === state.version) : p.files;
}

// ---- the page -------------------------------------------------------------------------------------------------------------------------
function say(text, kind = "") {
  const box = $("dlc-message");
  box.textContent = text;
  box.className = kind;
}

// The Tamagotchi the downloads are for: one button each, the one being played marked.
function drawDevices() {
  const list = $("dlc-device-list");
  list.replaceChildren();
  for (const [key, g] of Object.entries(GAMES)) {
    const label = document.createElement("label");
    const radio = document.createElement("input");
    radio.type = "radio";
    radio.name = "dlc-device";
    radio.value = key;
    radio.checked = state.game === key;
    radio.addEventListener("change", () => pick(key, true));
    label.append(radio, g.name);
    if (state.playing === key) {
      const now = document.createElement("span");
      now.className = "quiet";
      now.textContent = "playing now";
      label.append(now);
    }
    list.append(label);
  }
}

function pick(game, byHand) {
  if (byHand) state.picked = true;
  if (game !== state.game) { state.plan = null; say(""); }
  state.game = game;
  show();
  showPlan();
}

function show() {
  const connected = !!page.board;
  $("dlc-section").hidden = !connected || !state.listing;
  $("dlc-hint").hidden = connected;
  if (!connected || !state.listing) return;
  drawDevices();
  const g = state.game && GAMES[state.game];
  const path = (state.listing.nowPlayingPath || "").toLowerCase();
  const file = path && state.listing.files.find((f) => f.path.toLowerCase() === path);
  const playing = (file && file.game) || state.listing.nowPlaying || "";   // the game's name as the game list gives it, else the file's
  $("dlc-game").textContent = state.playing ? "" : playing ? `Your device is playing ${playing}, which has no downloads. You can still add them for another game.` : "";
  $("dlc-pick").disabled = !g;
  $("dlc-what").textContent = g ? `Takes ${g.what}. In a folder, the folders inside it are looked through too.` : "Choose a Tamagotchi first.";
  $("dlc-files").accept = g ? [g.ext, g.text, g.chip, ...(g.also || [])].filter(Boolean).join(",") : "";
}

function showPlan() {
  const p = state.plan;
  if (!p) { $("dlc-plan").hidden = true; return; }
  const ask = asksVersion(p), files = toSend(p);
  $("dlc-version").hidden = !ask;
  for (const radio of document.querySelectorAll('input[name="dlc-version"]')) radio.checked = radio.value === state.version;
  const counts = {};
  for (const f of files) {
    const where = f.card.split("/")[2] || "";
    counts[where] = (counts[where] || 0) + 1;
  }
  const rows = Object.keys(counts).sort().map((k) => `<tr><td>${k.replace(/\.bin$/i, "")}</td><td>${counts[k]}</td></tr>`).join("");
  const asIs = { figures: "Figures", smart: "TamaSma Cards" }[state.game];
  $("dlc-counts").innerHTML = asIs ? `<tr><td>${asIs}</td><td>${files.length}</td></tr>` : rows;
  const skipped = Object.entries(p.leftOut).filter(([, n]) => n).map(([why, n]) => `${n} ${why}`).join(", ");
  $("dlc-left-out").textContent = skipped ? `Left out: ${skipped}.` : "";
  $("dlc-put").disabled = !files.length || (ask && !state.version);
  $("dlc-plan").hidden = false;
}

// The page runs one job at a time and drops a new one while another runs: what was chosen meanwhile (the connection still reading the card)
// waits its turn instead of being lost.
async function whenFree() {
  for (let i = 0; i < 600 && (page.busy || page.linking); i++) await new Promise((resolve) => setTimeout(resolve, 100));
}

async function choose(fileList) {
  if (!fileList || !fileList.length) return;
  const files = [...fileList];
  await whenFree();
  if (!state.game) return;
  state.plan = null;
  state.version = null;
  showPlan();
  await runJob("Sorting your downloads", async () => {
    state.plan = await plan(files, state.game);
    say(state.plan.files.length ? "" : `No ${GAMES[state.game].what.replace(/ \(.*$/, "")} found in what you chose.`, state.plan.files.length ? "" : "error");
  }, "dlc");
  showPlan();
}

async function putOnTama() {
  await whenFree();
  const p = state.plan, game = state.game;
  if (!p || !page.board) return;
  await runJob("Uploading", async () => {
    const board = page.board;
    const onCard = new Map(cardEntries().filter((e) => e.type === "file").map((e) => [e.path.toLowerCase(), e.size]));
    // A figure is found by the board wherever it is (the card's top folder, /figures, /roms/figures): one of the same name and size anywhere
    // is already there, and a second copy would only show twice in Load figure.
    const baseOf = (path) => path.slice(path.lastIndexOf("/") + 1).toLowerCase();
    const figuresOnCard = new Set(game === "figures" ? [...onCard].map(([path, size]) => `${baseOf(path)}\n${size}`) : []);
    const asIs = !!GAMES[game].asIs;
    const files = toSend(p), names = files.map((f) => f.name).filter(Boolean);
    const todo = files.filter((f) => onCard.get(f.card.toLowerCase()) !== f.file.size && !figuresOnCard.has(`${baseOf(f.card)}\n${f.file.size}`));
    // The bar is the bytes the device has taken, of all the files to send: 93 % of it; the names and reading the card are the rest.
    const total = todo.reduce((sum, f) => sum + f.file.size, 0) || 1;
    let before = 0;   // the bytes of the files done with
    setProgress("", 0);
    for (const { file, card } of todo) {
      await board.upload(card, new Uint8Array(await file.arrayBuffer()), (sent) => setProgress("", 0.93 * (before + sent) / total));
      before += file.size;
    }
    setProgress("", 0.93);
    if (!asIs && names.length) {   // the card's names.txt: this game's names, the new ones added to the ones already there
      const path = `${GAMES[game].folder}/names.txt`;
      let lines = [];
      if (onCard.has(path.toLowerCase())) lines = new TextDecoder().decode(await board.download(path)).split("\n").filter((l) => l.trim());
      const byCrc = new Map(lines.map((l) => [l.split("\t")[0], l]));
      for (const l of names) byCrc.set(l.split("\t")[0], l);
      await board.upload(path, new TextEncoder().encode([...byCrc.values()].join("\n") + "\n"));
    }
    setProgress("", 0.97);
    await refreshCard();   // what is on the card now: a second press skips what this one put there
    const sent = todo.length, already = files.length - todo.length;
    say(`Done: ${sent} put on your device${already ? `, ${already} were already there` : ""}.`);
  }, "dlc");
}

window.addEventListener("tamacube:listing", (event) => {
  state.listing = event.detail;
  const path = (state.listing && state.listing.nowPlayingPath || "").toLowerCase();
  const file = path && state.listing.files.find((f) => f.path.toLowerCase() === path);
  state.playing = path === "/smart.bin" || (file && file.app === "smart") ? "smart" : gameOf(file && file.device);   // (the Smart is not a game of the main app's: it is known by its name)
  // The game being played is the one picked, until the owner picks one by hand: that choice stays while the board is connected.
  pick(state.picked ? state.game : state.playing || state.game, false);
});
window.addEventListener("tamacube:disconnected", () => { state.listing = null; state.game = null; state.playing = null; state.picked = false; state.plan = null; showPlan(); show(); say(""); });

$("dlc-folder-button").addEventListener("click", () => $("dlc-folder").click());
$("dlc-files-button").addEventListener("click", () => $("dlc-files").click());
$("dlc-folder").addEventListener("change", (e) => { choose(e.target.files); e.target.value = ""; });
$("dlc-files").addEventListener("change", (e) => { choose(e.target.files); e.target.value = ""; });
for (const radio of document.querySelectorAll('input[name="dlc-version"]')) radio.addEventListener("change", () => { state.version = radio.value; showPlan(); });
$("dlc-put").addEventListener("click", putOnTama);
show();
