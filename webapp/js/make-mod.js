// The Make a mod page (#make-mod, no tab: linked from the Mods tab): a game and a changed copy of it in, a mod file out (mod-maker.js).
// It needs no device, and the files stay in the browser.
import { MOD_VERSIONS_MAX, makeMod, modVersion, readGame } from "./mod-maker.js";
import { modPath } from "./mod-file.js";

const $ = (id) => document.getElementById(id);
const pairs = [];   // one for each version of the game: {row, files: [original, changed], found, problem}
let working = 0;

function say(what, error = false) {
  $("make-message").textContent = what;
  $("make-message").className = error ? "error" : "";
}

function show() {
  pairs.forEach((pair, i) => {
    pair.row.querySelector("legend").textContent = pairs.length > 1 ? `Version ${i + 1}` : "Your files";
    pair.row.querySelector(".make-remove").hidden = pairs.length < 2;
  });
  $("make-more").hidden = pairs.length >= MOD_VERSIONS_MAX || !pairs[pairs.length - 1].found;
  $("make-go").disabled = working > 0;
}

async function look(pair) {
  const line = pair.row.querySelector(".make-found"), files = [...pair.files];
  const tell = (what, error = false) => { line.textContent = what; line.className = "make-found" + (error ? " error" : ""); };
  Object.assign(pair, { found: null, problem: "" });
  say("");
  tell("");
  if (!files.some(Boolean)) return show();
  working++;
  show();
  let found = null, problem = "", games = [];
  try {
    for (const file of files) {
      if (!file) continue;
      if (file.size > 0x1000000) throw new Error(`${file.name} is not a game you can make mods for.`);
      games.push(readGame(new Uint8Array(await file.arrayBuffer()), file.name));
    }
    if (games.length === 2) found = modVersion(...games);
  } catch (error) {
    problem = error.name === "NotReadableError" || error.name === "NotFoundError" ? "This file has changed or moved. Choose it again." : error.message || String(error);
  }
  working--;
  if (files.every((file, i) => file === pair.files[i])) {   // (another file may have been chosen meanwhile)
    Object.assign(pair, { found, problem });
    if (problem) tell(problem, true);
    else if (found) tell(`${found.title}: ${found.changes} ${found.changes === 1 ? "change" : "changes"}, ${found.bytes.toLocaleString("en")} bytes.`);
    else tell(`${games[0].title}.`);
  }
  show();
}

function addPair() {
  const row = $("make-pair").content.firstElementChild.cloneNode(true), pair = { row, files: [null, null], found: null, problem: "" };
  row.querySelectorAll('input[type="file"]').forEach((input, i) => input.addEventListener("change", () => { pair.files[i] = input.files[0] || null; look(pair); }));
  row.querySelector(".make-remove").addEventListener("click", () => {
    pairs.splice(pairs.indexOf(pair), 1);
    row.remove();
    say("");
    show();
    $("make-more").focus();
  });
  pairs.push(pair);
  $("make-pairs").append(row);
  show();
  return pair;
}

$("make-more").addEventListener("click", () => addPair().row.querySelector("input").focus());

$("make-form").addEventListener("submit", (event) => {
  event.preventDefault();
  if (working) return;
  const text = (id) => $(id).value.trim(), used = pairs.filter((pair) => pair.files.some(Boolean));
  try {
    if (!used.length) throw new Error("Choose the original game and the changed game first.");
    const missing = used.find((pair) => !pair.found);
    if (missing) throw new Error(missing.problem || "Choose both files: the original game and the changed game.");
    if (!text("make-name")) throw new Error("Give your mod a name.");
    if (!text("make-author")) throw new Error("Fill in who made it.");
    const name = text("make-name"), { file, big } = makeMod(used.map((pair) => pair.found), { name, author: text("make-author"), about: text("make-about"), version: text("make-version") || "1.0" });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([file], { type: "application/octet-stream" }));
    a.download = modPath(name).split("/").pop();
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
    const games = [...new Set(used.map((pair) => pair.found.title))].join(", ");
    say(`${a.download} is in your downloads. It's for: ${games}.${big ? " It's a big mod, so it won't fit in the largest games, such as the m!x." : ""} To try it, open Mods and press Add your own mod.`);
  } catch (error) { say(error.message || String(error), true); }
});

addPair();
