// The Screenshots tab: the pictures the device took of its games, to look at, save and delete. Shaking the device takes one: a PNG file of 10
// to 30 KB in /screenshots on its card, named after the game's file and numbered ("plus_color_0003.png"); the Replay mod puts its GIFs there too. The device's side is serial l, f
// and E (docs/SERIAL.md), which every Tamacube firmware has, the Pix's and the Smart's apps from after 0.9.11.
import { page, cardEntries, refreshCard, forgetEntry, gameKindAt, runJob, setProgress, setBarLabel } from "./files.js";
import { zip } from "./zip.js";

const $ = (id) => document.getElementById(id);
const here = () => !$("panel-screenshots").hidden;
const free = () => !!page.board && !page.busy && !page.linking;

let shots = [];             // all on the device, by game and the newest first: {path, file, size, game, kind, label, number, old, data, url, failed, tile}
// Which of them are shown, and so copied: one Tamagotchi's, or all (the owner, 30 December: copying 61 at once took forever).
const ALL = "*";
let chosen = null;          // a shot's kind, ALL, or null: nothing picked yet
let view = [];              // the shots of the chosen one
const picked = new Set();   // the ticked ones
let shown = null;           // the one in the big view

const count = (n) => `${n} screenshot${n === 1 ? "" : "s"}`;

function say(text, error = false) {
  for (const id of ["shots-message", "viewer-message"]) {
    const near = (id === "viewer-message") === $("viewer").open;   // the page's own line lies under the big view
    $(id).textContent = near ? text : "";
    $(id).className = error ? "error" : "";
  }
}

// ---- what is on the card ------------------------------------------------------------------------------------------------------------------

const isShot = (path) => /^\/screenshots\/[^./][^/]*$/i.test(path);

// The device names a screenshot after the game's file, with only its letters, digits, - and _, and no more than 23 of them (shake.cpp).
let gameNames = new Map();   // that name -> {name: the file's own, kind: which Tamagotchi it is}
function readCard() {
  const files = cardEntries().filter((entry) => entry.type === "file");
  gameNames = new Map();
  for (const { path } of files) {
    const name = path.split("/").pop();
    if (/\.bin(\.sav)?$/i.test(name)) gameNames.set(name.split(".")[0].replace(/[^A-Za-z0-9_-]/g, "").slice(0, 23), { name: name.replace(/\.bin(\.sav)?$/i, ""), kind: gameKindAt(path) });
  }
  const before = new Map(shots.map((shot) => [shot.path, shot]));
  const now = [];
  for (const { path, size } of files) {
    if (!isShot(path)) continue;
    const known = before.get(path);
    if (known && known.size === size) before.delete(path);
    now.push(before.has(path) || !known ? shotOf(path, size) : known);
  }
  forget([...before.values()]);   // gone from the card, or another picture by now
  shots = now;
  arrange();
}

// "[shake] screenshot saved /screenshots/plus_color_0012.png (in 1510 ms, ...)": taken while the page looks on, it shows at once. The device
// uses the number of a deleted one again, so one with a known name is a new picture and takes the old one's place.
function noticeLine(line) {
  const saved = line.match(/^\[(?:shake\] screenshot|replay\]) saved (\/screenshots\/\S+)/);
  if (!saved || !page.board) return;
  const fresh = shotOf(saved[1], null), old = shots.find((shot) => shot.path === fresh.path);
  if (old) forget([old]);
  if (old && old === shown) shown = fresh;
  shots.push(fresh);
  arrange();
}

// size: null while it is not known. (Firmware from before 30 November saved BMP files, with numbers of their own.)
function shotOf(path, size) {
  const file = path.split("/").pop(), old = /\.bmp$/i.test(file);
  const [, stem, number] = file.match(/^(.+)_(\d{4})(?:\.\w*)?$/) || [null, file, null];
  const { name = stem, kind = "" } = gameNames.get(stem) || {};   // (a game that is no longer on the card goes by the picture's own name)
  return { path, file, size, old, game: name, kind: kind || name, number: Number(number), label: number ? Number(number) + (old ? ".bmp" : "") : file };
}

function forget(list) {
  for (const shot of list) {
    if (shot.url) URL.revokeObjectURL(shot.url);
    picked.delete(shot);
  }
  shots = shots.filter((shot) => !list.includes(shot));
}

// ---- the pictures: the chosen Tamagotchi's are copied from the device while this tab is open, the one in the big view first, then the ones in sight. The bar is the
// bytes that have arrived, of all there are to copy. Another tab gets the device after the picture on its way -------------------------------

async function fetchData(shot, progress) {
  for (let tries = 1; !shot.data; tries++) {
    try {
      shot.data = await page.board.download(shot.path, progress);
    } catch (error) {
      if (tries === 3 || !page.board) throw error;   // (a line the game prints in the middle of a file spoils that copy)
    }
  }
}

// By its first bytes: until 5 December long names lost their ending.
function endingOf(data) {
  return data[0] === 0x89 && data[1] === 0x50 ? ".png" : data[0] === 0x47 && data[1] === 0x49 ? ".gif" : data[0] === 0x42 && data[1] === 0x4d ? ".bmp" : "";
}

const inSight = new Set();
const watch = new IntersectionObserver((seen) => {
  for (const { target, isIntersecting } of seen) {
    if (isIntersecting) inSight.add(target.shot);
    else inSight.delete(target.shot);
  }
});

const waits = (shot) => !shot.data && !shot.failed;
async function load() {
  if (!here() || !free() || !view.some(waits)) return;
  const next = () => {
    const left = view.filter(waits);
    return left.find((shot) => shot === shown) || left.find((shot) => inSight.has(shot)) || left[0];
  };
  let done = 0, of = chosen;
  const label = () => `Loading ${count(view.filter(waits).length)}`;
  await runJob(label(), async () => {
    setProgress("", 0);
    for (let shot = next(); shot && here(); shot = next()) {
      if (of !== chosen) {   // another one was picked meanwhile: the bar is about that one's now
        of = chosen;
        done = 0;
        setBarLabel(label());
      }
      let size = shot.size;
      const progress = (got, all) => {
        size = all;
        setProgress("", (done + got) / (done + size + view.reduce((sum, one) => sum + (waits(one) && one !== shot ? one.size : 0), 0)));
      };
      try {
        await fetchData(shot, progress);
        shot.size = shot.data.length;
        const ending = endingOf(shot.data);
        if (ending) shot.url = URL.createObjectURL(new Blob([shot.data], { type: `image/${ending.slice(1)}` }));
        shot.failed = !ending;
      } catch {
        shot.failed = true;
      }
      done += size;
      if (shot.tile) showPicture(shot.tile.picture, shot);
      if (shot === shown) renderViewer();
    }
    return !view.some(waits);
  }, "shots");
  load();   // (one taken while the bar went away, or this tab opened again meanwhile)
}

function showPicture(box, shot, meanwhile = "") {
  if (!shot.url) {
    box.textContent = waits(shot) ? meanwhile : "Can't be read";
    return;
  }
  if (box.firstElementChild?.src === shot.url) return;
  const picture = document.createElement("img");
  picture.alt = "";
  picture.src = shot.url;
  box.replaceChildren(picture);
}

// ---- save and delete ------------------------------------------------------------------------------------------------------------------

// The file's name on the computer: as on the card, with its ending if that was lost.
function fileName(shot) {
  const ending = endingOf(shot.data);
  return !ending || shot.file.toLowerCase().endsWith(ending) ? shot.file : shot.file.replace(/\.\w{0,2}$/, "") + ending;
}

function download(blob, name) {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 60000);
}

// One is saved as it is, several as one ZIP file: a browser holds back a page that saves many files.
function save(list) {
  const lost = list.filter((shot) => !shot.data).length;
  list = list.filter((shot) => shot.data);
  if (!list.length) {
    say("The device could not send it. Press Refresh, then try again.", true);
    return;
  }
  if (list.length === 1 && !lost) {
    say("");
    download(new Blob([list[0].data]), fileName(list[0]));
    return;
  }
  const now = new Date(), two = (n) => String(n).padStart(2, "0");
  const name = `tamacube-screenshots-${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}.zip`;
  download(zip(list.map((shot) => ({ name: fileName(shot), data: shot.data }))), name);
  say(`Saved ${count(list.length)} in ${name}.${lost ? ` The device could not send ${lost}: press Refresh, then try again.` : ""}`, lost > 0);
}

// Only what the page has shown is deleted: the card is read first, and a file that is another one by now (its size tells) stays and is
// loaded again. The same after a delete that went wrong: the picture may be gone all the same.
async function remove(list) {
  if (!free() || !list.length) return;
  let problem = "";
  const gone = [];
  say("");
  await runJob(`Deleting ${count(list.length)}`, async () => {
    let changed = 0;
    try {
      const sizes = new Map((await page.board.listAll()).map((entry) => [entry.path, entry.size]));
      for (const shot of list) {
        setProgress("", gone.length / list.length);
        if (!shots.includes(shot) || !sizes.has(shot.path) || (shot.size !== null && shot.size !== sizes.get(shot.path))) {
          changed++;
          continue;
        }
        await page.board.remove(shot.path);
        forgetEntry(shot.path);
        gone.push(shot);
      }
    } catch (error) {
      problem = error.message || String(error);
    }
    if (changed && !problem) problem = `${gone.length ? `Deleted ${count(gone.length)}. ` : ""}${changed === 1 ? "One" : changed} changed on the device meanwhile, so not deleted. Look at ${changed === 1 ? "it" : "them"} again first.`;
    const at = view.indexOf(shown), rest = view.filter((shot) => !gone.includes(shot));
    forget(gone);
    if (gone.includes(shown)) shown = rest[Math.min(at, rest.length - 1)] || null;   // the big view goes on to the next one
    arrange();
    if (problem && page.board) await refreshCard().catch(() => {});
  }, "shots");
  if (problem) say(problem, true);
  else if (!$("viewer").open) say(`Deleted ${count(gone.length)}.`);
  load();
}

// A Delete button asks on itself: pressed, it says "Sure?"; pressed again, it deletes what it asked about.
// The question is taken back by a press on anything else, and when another picture comes into the big view or the list changes.
let asking = null, askedAt = 0, askedFor = [];
function deletePress(button, list) {
  if (asking !== button) {
    asking = button;
    askedFor = list;
    askedAt = Date.now();
    button.style.minWidth = `${button.offsetWidth}px`;   // (the buttons beside it stay where they are)
    button.textContent = "Sure?";
  } else if (Date.now() - askedAt > 400) {   // (a double click is not a yes)
    const sure = askedFor;
    stopAsking();
    remove(sure);
  }
}
function stopAsking() {
  if (!asking) return;
  asking.style.minWidth = "";
  asking = null;
  renderPicked();
}
document.addEventListener("click", (event) => { if (event.target !== asking) stopAsking(); }, true);

// ---- drawing it -----------------------------------------------------------------------------------------------------------------------

function tickBox(words, name, list) {
  const label = document.createElement("label"), tick = document.createElement("input");
  tick.type = "checkbox";
  tick.setAttribute("aria-label", `Select ${name}`);
  tick.addEventListener("change", () => {
    for (const shot of list) {
      if (tick.checked) picked.add(shot);
      else picked.delete(shot);
    }
    say("");
    renderPicked();
  });
  label.append(tick, words);
  label.tick = tick;
  return label;
}

// The Tamagotchis there are pictures of, and all of them: one list to pick from.
function drawDevices(kinds) {
  const names = [...kinds].sort((a, b) => a[0].localeCompare(b[0], undefined, { sensitivity: "base", numeric: true }));
  const options = [...names, [ALL, shots.length]].map(([kind, many]) => new Option(`${kind === ALL ? "All" : kind} (${many})`, kind));
  if (chosen === null) {
    options.unshift(new Option("Choose a Tamagotchi", ""));
    options[0].disabled = true;
  }
  $("shots-device").replaceChildren(...options);
  $("shots-device").value = chosen ?? "";
  $("shots-device").hidden = kinds.size < 2;
}

let games = [];   // the lists on the page: {tick, list}
function arrange() {
  shots.sort((a, b) => a.game.localeCompare(b.game, undefined, { sensitivity: "base", numeric: true }) || a.old - b.old || b.number - a.number || a.file.localeCompare(b.file));
  watch.disconnect();
  inSight.clear();
  const kinds = new Map();
  for (const shot of shots) kinds.set(shot.kind, (kinds.get(shot.kind) || 0) + 1);
  if (kinds.size === 1 && chosen !== ALL) chosen = shots[0].kind;   // (nothing to pick)
  if (chosen !== ALL && !kinds.has(chosen)) chosen = null;
  view = shots.filter((shot) => chosen === ALL || shot.kind === chosen);
  for (const shot of [...picked]) if (!view.includes(shot)) picked.delete(shot);   // what is out of sight is never saved or deleted with the rest
  drawDevices(kinds);
  const lists = new Map();
  for (const shot of view) lists.set(shot.game, [...(lists.get(shot.game) || []), shot]);
  games = [];
  $("shots-games").replaceChildren(...[...lists].map(([game, list]) => {
    const head = document.createElement("h3"), grid = document.createElement("div"), part = document.createElement("section");
    const all = tickBox(game, `all of ${game}`, list), many = document.createElement("span");
    many.className = "quiet";
    many.textContent = list.length;
    head.append(all, many);
    grid.className = "shots-grid";
    grid.append(...list.map((shot) => {
      const name = `${shot.game} ${shot.label}`, picture = document.createElement("button"), tile = document.createElement("div");
      picture.type = "button";
      picture.className = "shot-picture";
      picture.setAttribute("aria-label", name);
      picture.addEventListener("click", () => openViewer(shot));
      const label = tickBox(shot.label, name, [shot]);
      tile.className = "shot";
      tile.append(picture, label);
      tile.shot = shot;
      shot.tile = Object.assign(tile, { picture, tick: label.tick });
      showPicture(picture, shot);
      watch.observe(tile);
      return tile;
    }));
    games.push({ tick: all.tick, list });
    part.append(head, grid);
    return part;
  }));
  if (shown && !view.includes(shown)) shown = null;
  stopAsking();
  render();
}

const ticked = () => (picked.size ? view.filter((shot) => picked.has(shot)) : view);
function renderPicked() {
  for (const shot of view) {
    shot.tile.tick.checked = picked.has(shot);
    shot.tile.classList.toggle("on", picked.has(shot));
  }
  for (const { tick, list } of [...games, { tick: $("shots-all"), list: view }]) {
    const on = list.filter((shot) => picked.has(shot)).length;
    tick.checked = on > 0 && on === list.length;
    tick.indeterminate = on > 0 && on < list.length;
  }
  $("shots-save").textContent = picked.size ? `Save selected (${picked.size})` : "Save all";
  $("shots-save").disabled = ticked().some(waits);
  $("shots-delete").hidden = !picked.size;
  if (asking !== $("shots-delete")) $("shots-delete").textContent = `Delete selected (${picked.size})`;
  if (asking !== $("viewer-delete")) $("viewer-delete").textContent = "Delete";
}

function render() {
  $("shots-refresh").hidden = !page.board;
  $("shots-hint").textContent = !page.board ? "Press Connect device to see the ones on your device." : "None on your device yet.";
  $("shots-hint").hidden = !!page.board && (page.busy || shots.length > 0);
  $("shots").hidden = !shots.length;
  for (const id of ["shots-all-label", "shots-save", "shots-games"]) $(id).hidden = !view.length;
  for (const id of ["shots-refresh", "shots-delete", "viewer-delete"]) $(id).disabled = !free();
  renderPicked();
  renderViewer();
}

// ---- the big view -----------------------------------------------------------------------------------------------------------------------

function renderViewer() {
  if (!shown) {
    if ($("viewer").open) $("viewer").close();
    return;
  }
  const at = view.indexOf(shown);
  $("viewer-title").textContent = `${shown.game} ${shown.label}`;
  $("viewer-place").textContent = `${at + 1} of ${view.length}`;
  $("viewer-previous").disabled = at === 0;
  $("viewer-next").disabled = at === view.length - 1;
  $("viewer-save").disabled = !shown.data;
  showPicture($("viewer-picture"), shown, "Loading...");
}

function openViewer(shot) {
  stopAsking();   // (the arrow keys bring another picture without a click: a "Sure?" was about the one before)
  shown = shot;
  if (!shot.data) shot.failed = false;   // (one the device could not send: another try)
  if (!$("viewer").open) $("viewer").showModal();
  say("");
  renderViewer();
  load();
}

function step(by) {
  const next = view[view.indexOf(shown) + by];
  if (next) openViewer(next);
}

// ---- the buttons -----------------------------------------------------------------------------------------------------------------------

$("shots-device").addEventListener("change", () => {
  chosen = $("shots-device").value;
  say("");
  arrange();
  load();
});
$("shots-refresh").addEventListener("click", () => { say(""); runJob("Looking for screenshots", refreshCard, "shots"); });
$("shots-all").addEventListener("change", (event) => {
  for (const shot of view) {
    if (event.target.checked) picked.add(shot);
    else picked.delete(shot);
  }
  say("");
  renderPicked();
});
$("shots-save").addEventListener("click", () => save(ticked()));
$("shots-delete").addEventListener("click", () => deletePress($("shots-delete"), view.filter((shot) => picked.has(shot))));
$("viewer-previous").addEventListener("click", () => step(-1));
$("viewer-next").addEventListener("click", () => step(1));
$("viewer-save").addEventListener("click", () => save([shown]));
$("viewer-delete").addEventListener("click", () => deletePress($("viewer-delete"), [shown]));
$("viewer-close").addEventListener("click", () => $("viewer").close());
$("viewer").addEventListener("close", () => { shown = null; stopAsking(); });
document.addEventListener("keydown", (event) => {   // (not the viewer's own: a button that has just been switched off gives the keys to the page)
  if (!$("viewer").open) return;
  if (event.key === "ArrowLeft") step(-1);
  else if (event.key === "ArrowRight") step(1);
});

window.addEventListener("tamacube:listing", () => { readCard(); load(); });
window.addEventListener("tamacube:line", (event) => { noticeLine(event.detail); load(); });
window.addEventListener("tamacube:tab", (event) => { if (event.detail === "screenshots") load(); });
window.addEventListener("tamacube:state", render);   // connected, busy, free again
window.addEventListener("tamacube:disconnected", () => { forget(shots); chosen = null; say(""); arrange(); });
render();
