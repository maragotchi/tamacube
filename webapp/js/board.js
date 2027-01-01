// The board's serial commands (docs/SERIAL.md): v version, J list the card, F store a file, f send a file back, E delete a file.
import { crc32, hex32 } from "./checksums.js";
import { PATH_BYTES, PATH_BYTES_EARLIER, FIRST_VERSION_WITH_LONG_NAMES } from "./rom-names.js";

const CHUNK = 4096;
const UPLOAD_TRIES = 3;
const CREDITS_IN_FLIGHT = 3;
export const BORDERS_MOST = 250, BORDERS_EARLIER = 40;
const FIRST_VERSION_WITH_MANY_BORDERS = "0.9.13";
const FIRST_VERSION_THAT_STOPS = "0.9.12";   // sending a file, when the page asks for something else
const FIRST_VERSION_WITH_FILE_COMMANDS = "1.1.0";   // (of the numbers before Tamacube's own, see fromBeforeOwnNumbers)

export function compareVersions(a, b) {
  const x = String(a).split(".").map(Number), y = String(b).split(".").map(Number);
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (x[i] || 0) - (y[i] || 0);
    if (d) return d < 0 ? -1 : 1;
  }
  return 0;
}

// Tamacube counts its own versions from 0.9.0 (5 December 2026; 1.0.0 is the first release). Before that its builds carried Tama-emu32's
// numbers, 1.0.0 to 1.2.0. So firmware (on a device or in a release) with a number of 1 or more that was built before 6 December 2026, or
// that gives no build time (Tama-emu32 1.0.0), is from before Tamacube's own numbers and older than every one of them.
const OWN_NUMBERS_SINCE = new Date(2026, 11, 6).getTime();
const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

// When firmware was built, in ms: "Dec  5 2026 15:07:56" (what a device says) or "2026-12-05 16:22" (a release's manifest); null: not readable.
export function builtTime(built) {
  const text = String(built || "");
  let m = text.match(/^([A-Z][a-z]{2})\s+(\d{1,2})\s+(\d{4})(?:\s+(\d{1,2}):(\d\d))?/);
  if (m && MONTHS.includes(m[1])) return new Date(Number(m[3]), MONTHS.indexOf(m[1]), Number(m[2]), Number(m[4] || 0), Number(m[5] || 0)).getTime();
  m = text.match(/^(\d{4})-(\d\d)-(\d\d)(?:[ T](\d\d):(\d\d))?/);
  if (m) return new Date(Number(m[1]), Number(m[2]) - 1, Number(m[3]), Number(m[4] || 0), Number(m[5] || 0)).getTime();
  return null;
}

// firmware: {version, built}, a Board or a release's manifest.
export function fromBeforeOwnNumbers(firmware) {
  if (!firmware || !firmware.version || compareVersions(firmware.version, "1.0.0") < 0) return false;
  const time = builtTime(firmware.built);
  return time === null || time < OWN_NUMBERS_SINCE;
}

// Which firmware is older: -1 a, 1 b, 0 the same version.
export function compareFirmware(a, b) {
  const early = fromBeforeOwnNumbers(a), other = fromBeforeOwnNumbers(b);
  if (early !== other) return early ? -1 : 1;
  return compareVersions(a.version, b.version);
}

// What the device printed around one request, kept for the browser's console (F12) when the request fails, and only then: the page's
// own message stays one line, and "The device isn't responding" says nothing about what the device was doing (the owner, 8 December).
// Listens beside whoever reads the port, so it takes nothing from them; it goes on for a while after the failure, as a device that was
// only busy answers late. `sent`: the request, as it went to the device. `what`: what failed, in the record's first line ("a transfer":
// an upload; "connecting", "the card's file list", "the game list": the same day, when a tester's page called a card that still ran
// its games not working and the console had nothing to say about it).
// A list can be thousands of lines: the first and the last RECORD_EDGE are kept, the ones between are counted.
const RECORD_AFTER_MS = 10000;
const RECORD_EDGE = 80;
function requestRecord(link, sent, what = "a transfer") {
  const start = Date.now();
  const clean = (text) => text.replace(/[^\x20-\x7e]/g, "").trim();
  const decoder = new TextDecoder("latin1");
  const before = clean(decoder.decode(link.buffer.slice(-200)).split("\n").filter((l) => clean(l)).pop() || "");   // (unread when the request went out)
  const first = [], last = [];   // [ms since the request, text]
  let between = 0, pending = "";
  const keep = (ms, text) => {
    if (first.length < RECORD_EDGE) { first.push([ms, text]); return; }
    last.push([ms, text]);
    if (last.length > RECORD_EDGE) { last.shift(); between++; }
  };
  const stop = link.listen((bytes) => {
    const parts = (pending + decoder.decode(bytes)).split("\n");
    pending = parts.pop().slice(-300);
    for (const part of parts) if (clean(part)) keep(Date.now() - start, clean(part));
  });
  const stamp = (ms) => `+${(ms / 1000).toFixed(1)} s`;
  return {
    drop: stop,   // it worked: nothing is written
    // notes: more lines for the record's head (which firmware, what was counted).
    failed(error, notes = []) {
      const at = Date.now() - start;
      setTimeout(() => {
        stop();
        if (clean(pending)) keep(Date.now() - start, clean(pending) + " (no line end)");
        const lines = first.concat(between ? [[last[0][0], `(${between} more lines here)`]] : [], last);
        const show = (from, to) => { const some = lines.filter(([ms]) => ms > from && ms <= to); return some.length ? some.map(([ms, text]) => `    ${stamp(ms)}  ${text}`) : ["    (nothing)"]; };
        console.log([
          `[tamacube] ${what} failed: ${error && error.message ? error.message : error}`,
          `  sent: ${sent}`,
          ...notes.map((note) => `  ${note}`),
          `  browser: ${typeof navigator !== "undefined" ? navigator.userAgent : "(not a browser)"}`,
          `  failed ${stamp(at)} after the request`,
          `  unread from the device when the request went out: ${before || "(nothing)"}`,
          "  the device printed, until the failure:",
          ...show(-1, at),
          `  and in the ${RECORD_AFTER_MS / 1000} s after it:`,
          ...show(at, Infinity),
        ].join("\n"));
      }, RECORD_AFTER_MS);
    },
  };
}

export class Board {
  constructor(link) {
    this.link = link;
    this.version = null;
    this.built = null;        // the build time as the device says it ("Dec  5 2026 15:07:56"); null: it said none
    this.builtFor = null;     // the device its firmware says it was built for ("LCD-1.54"); null: it says nothing (devices.js)
    this.app = null;          // "pix" or "smart": it plays that one (its app answers as the Tamagotchi app does; only the clock is not its business)
    this.waitingForRom = false;
  }

  // Waits for the firmware to answer. Opening the port can restart the board, and a restarting board only reads its serial port once the
  // game is loaded (several seconds), so "v" is repeated and every line that arrives is looked at, not just the answer to the last one.
  // Whichever app runs, the page works the same (the owner, 30 December: one cohesive app). Only the Pix's and the Smart's apps up to 0.9.11 don't
  // know "v": their own lines tell that it is one of them, and the page says so after five seconds.
  async handshake(maxSeconds = 30) {
    const link = this.link;
    const versionLine = /Tama-emu32 ([\d.]+), built (.*?), (game (.*)|waiting for a ROM)/;
    const otherAppLine = /^\[(pix|smart)\] TamaCube ([\d.]+), built (.*)$/;
    const otherApp = /^\[(pix|smart)\]|^\[pwr\] key pins now/, OTHER_APP_MS = 5000;
    const oldApp = () => Object.assign(new Error("Your device is playing the Pix or the Smart. Hold C on it, choose another game, then connect again."), { oldApp: true });
    return link.exclusive(async () => {
      const start = Date.now();
      let otherSince = 0;
      let probedList = false, sawRomList = false, asked = 0;
      link.discardInput();
      const record = requestRecord(link, "v (again every 1.2 s)", "connecting");
      try {
        while (Date.now() - start < maxSeconds * 1000) {
          await link.write("v\n");
          // The third wait is a long one. A page that went away in the middle of a file leaves the device waiting for its next "n", and
          // firmware up to 0.9.11 takes every other byte as a sign that the page is still there: only five quiet seconds end that wait.
          const until = Date.now() + (++asked === 3 ? 6000 : 1200);
          while (Date.now() < until) {
            const line = await link.readLine(until - Date.now());
            if (line === null) break;
            const match = line.match(versionLine);
            if (match) {
              this.version = match[1];
              [this.built, this.builtFor = null] = match[2].split(" for ");
              this.waitingForRom = match[3] === "waiting for a ROM";
              this.game = this.waitingForRom ? null : match[4];
              this.app = null;
              record.drop();
              return true;
            }
            const other = line.match(otherAppLine);
            if (other) {
              [, this.app, this.version] = other;
              [this.built, this.builtFor = null] = other[3].split(" for ");
              this.game = null;
              this.waitingForRom = false;
              record.drop();
              return true;
            }
            if (/^\[roms\] now playing/.test(line)) sawRomList = true;
            else if (line) link.onLogLine(line);
            if (otherApp.test(line)) otherSince = otherSince || Date.now();
          }
          if (otherSince && Date.now() - otherSince > OTHER_APP_MS)
            throw oldApp();
          // Firmware 1.0.0 does not answer "v" while it waits for a ROM, but it does answer "J": ask once, late, so a slow start is not mistaken for that.
          if (!probedList && Date.now() - start > 12000) {
            probedList = true;
            await link.write("J\n");
          }
          if (sawRomList && Date.now() - start > 16000) {
            this.version = "1.0.0";
            this.built = null;
            this.waitingForRom = true;
            record.drop();
            return true;
          }
        }
        if (otherSince) throw oldApp();
      } catch (error) {
        record.failed(error);
        throw error;
      }
      record.failed(new Error(`the device sent no version line in ${maxSeconds} s`));
      return false;
    });
  }

  // For a failure record: which firmware answered, and what it said it was doing.
  get recordNote() {
    return `device: Tamacube firmware ${this.version || "unknown"}${this.built ? `, built ${this.built}` : ""}, ${this.waitingForRom ? "waiting for a ROM" : `game ${this.game || this.app || "unknown"}`}`;
  }

  get canManageFiles() {
    return !!this.version && this.atLeastEarly(FIRST_VERSION_WITH_FILE_COMMANDS);
  }

  // Has this firmware what came in with `version` of the numbers before Tamacube's own (1.1.0, 1.2.0)? Every build with one of Tamacube's own has.
  atLeastEarly(version) {
    return !fromBeforeOwnNumbers(this) || compareVersions(this.version, version) >= 0;
  }

  // The longest path of a game this device lists, in bytes (rom-names.js).
  get longestPath() {
    return fromBeforeOwnNumbers(this) || compareVersions(this.version, FIRST_VERSION_WITH_LONG_NAMES) < 0 ? PATH_BYTES_EARLIER : PATH_BYTES;
  }

  // How many borders this device lists (BOARD_BORDER_MAX in firmware/libraries/TamaBoard/src/board_frame.h).
  get borderLimit() {
    return fromBeforeOwnNumbers(this) || compareVersions(this.version, FIRST_VERSION_WITH_MANY_BORDERS) < 0 ? BORDERS_EARLIER : BORDERS_MOST;
  }

  // What the page calls this firmware: its number, or for a build from before Tamacube's own numbers (it says 1.2.0 or less) what it is.
  get versionText() {
    return fromBeforeOwnNumbers(this) ? "from before version 0.9" : this.version;
  }

  // The card as the board sees it: {nowPlaying, files: [{path, size, game}]}
  // The board mounts the card and reads every ROM's header before it prints the list (about a second), and prints the file lines after
  // another quiet moment, so this waits for the "[roms] microSD" line first and then for the board to stay quiet.
  // The board says how many games it found and then names them in one burst, faster than its USB buffer empties: firmware up to
  // 30 November lost the lines that did not fit (5 of 10 games arrived, another 7 the next time), and the page showed only those. So the
  // list is asked again until as many games as the board counted have been named; what each answer brought is kept.
  async list() {
    const link = this.link;
    return link.exclusive(async () => {
      const games = new Map();
      const families = new Map();   // the folder of /roms each game belongs in, where the firmware says (30 November on)
      const apps = new Map();       // a Smart or a Pix under a name of its own, and which it is (firmware 0.9.13 on)
      const files = [];
      let nowPlaying = null, nowPlayingPath = null, answered = false, counted = null;
      const record = requestRecord(link, "J (asked again until every game is named, 6 times at most)", "the game list");
      try {
      for (let attempt = 0; attempt < 6; attempt++) {
        link.discardInput();
        await link.write("J\n");
        const lines = [];
        const end = Date.now() + 10000;
        while (Date.now() < end) {
          const line = await link.readLine(end - Date.now());
          if (line === null) break;
          if (line) lines.push(line);
          if (/^\[roms\] microSD/.test(line)) break;
        }
        const complete = lines.some((l) => l.startsWith("[roms] microSD"));
        if (complete) lines.push(...(await link.collectLines(attempt ? 600 : 1500, 12000)));
        for (const line of lines) {
          let m;
          if (line.startsWith("[roms]")) answered = true;
          if ((m = line.match(/^\[roms\] now playing (.*)$/))) nowPlaying = m[1];
          else if ((m = line.match(/^\[roms\] playing file (.*)$/))) nowPlayingPath = m[1];
          else if ((m = line.match(/^\[roms\] microSD: (\d+) /))) counted = Number(m[1]);
          else if ((m = line.match(/^\[roms\]\s+(\S.*?) -> (.*?)(?: \[([a-z0-9-]+)\])?$/))) games.set(m[1], { title: m[2], device: m[3] || null });
          else if ((m = line.match(/^\[family\]\s+(.+) = (.+)$/))) families.set(m[1].toLowerCase(), m[2]);
          else if ((m = line.match(/^\[app\]\s+(.+) = (smart|pix-party|pix)$/))) apps.set(m[1].toLowerCase(), m[2]);
          else if ((m = line.match(/^\[card\]\s+(\S.*) (\d+)$/))) {
            if (!files.some((f) => f.path.toLowerCase() === m[1].toLowerCase())) files.push({ path: m[1], size: Number(m[2]) });
          }
        }
        if (complete && (counted === null || games.size >= counted)) break;
        if (!complete && attempt >= 1) break;   // a board that does not answer: two tries, as before
      }
      } catch (error) {   // (the cable was pulled)
        record.failed(error, [this.recordNote]);
        throw error;
      }
      // (The page goes on with what it has, as before; the console gets what the device sent.)
      const short = !answered ? "the device sent no game list" : counted === null ? "the game list's count line never arrived"
        : games.size < counted ? `the device counted ${counted} games and named ${games.size}` : "";
      if (short) record.failed(new Error(short), [this.recordNote]);
      else record.drop();
      for (const [path, rom] of games) {  // a game the board recognised always shows, even if its file line never arrived
        if (!/not a ROM/i.test(rom.title) && !files.some((f) => f.path.toLowerCase() === path.toLowerCase())) files.push({ path, size: null });
      }
      files.forEach((f) => {
        const entry = [...games].find(([path]) => path.toLowerCase() === f.path.toLowerCase());
        const known = entry && !/not a ROM/i.test(entry[1].title);
        f.game = known ? entry[1].title : null;      // the name the board gives it ("iD L E"), for showing
        f.device = known ? entry[1].device : null;   // what it is (the board's emulator profile, from the file's content): "idl"
        f.app = apps.get(f.path.toLowerCase()) || null;   // "smart", "pix-party", "pix"
        f.family = (known && families.get(f.path.toLowerCase())) || null;   // "iD L", "ON": its folder of /roms, or null (not told)
      });
      files.sort((a, b) => a.path.localeCompare(b.path));
      return { nowPlaying, nowPlayingPath, files, answered, counted };   // counted null: the device never said how many games the card holds
    });
  }

  // Stores `data` on the card as `path`. Returns when the board's checksum matched ours.
  async upload(path, data, progress) {
    const link = this.link;
    return link.exclusive(async () => {
      const record = requestRecord(link, `F${path},${data.length}`);
      try {
        const mine = hex32(crc32(data));
        let damaged = "";
        for (let tries = 1; ; tries++) {
          link.discardInput();
          await link.write(`F${path},${data.length}\n`);
          const ready = await link.waitForLine(/^\[sdput\] (ready|.*)$/, 15000);
          if (!ready) throw new Error("The device isn't responding. Press Refresh, then try again.");
          if (ready[1] !== "ready") throw new Error(damaged || "The device said: " + ready[0].replace("[sdput] ", ""));
          for (let offset = 0; offset < data.length; offset += CHUNK) {
            await link.write(data.subarray(offset, Math.min(offset + CHUNK, data.length)));
            const ack = await link.readExact(1, 30000); // one "." per chunk: the board drops bytes if we run ahead of it
            if (ack[0] !== 0x2e) throw new Error("The device lost track of the transfer at " + offset + " bytes.");
            if (progress && (offset / CHUNK) % 16 === 0) progress(offset, data.length);
          }
          const done = await link.waitForLine(/^\[sdput\] (done|FAILED)\b.*$/, 90000);
          if (!done) throw new Error("The device never said it was finished.");
          if (done[1] !== "done") throw new Error("The device reports: " + done[0].replace("[sdput] ", ""));
          const crc = (done[0].match(/crc ([0-9a-f]+)/) || [])[1];
          if (crc === mine) break;
          // Damaged on the way. When the PC asks the device for its name (a browser does as it starts), the device's USB chip can write that question over the first ten
          // bytes of the packet that is waiting (seen on 25 December, six times in one file). So it is sent once more.
          damaged = `Checksum mismatch (device ${crc}, file ${mine}). Try again.`;
          if (tries === UPLOAD_TRIES) throw new Error(damaged);
        }
        if (progress) progress(data.length, data.length);
        record.drop();
      } catch (error) {
        record.failed(error);   // (to the console, a few seconds from now; the page's message is the error itself, as before)
        throw error;
      }
    });
  }

  // Reads a file off the card. Resolves with a Uint8Array whose checksum matched the board's.
  async download(path, progress) {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`f${path}\n`);
      const ready = await link.waitForLine(/^\[sdget\] (ready (\d+)|.*)$/, 20000);
      if (!ready) throw new Error("The device did not answer.");
      if (!ready[2]) throw new Error("The device said: " + ready[0].replace("[sdget] ", ""));
      const size = Number(ready[2]);
      const out = new Uint8Array(size);
      const pieces = Math.ceil(size / CHUNK);
      const every = pieces > 64 ? 16 : 1;   // a small file (a save) reports every piece: every sixteenth would be its start and its end only
      let asked = 0;
      const ask = async () => { if (asked < pieces) { asked++; await link.write("n"); } };
      for (let i = 0; i < CREDITS_IN_FLIGHT; i++) await ask();
      for (let offset = 0; offset < size; offset += CHUNK) {
        const piece = await link.readExact(Math.min(CHUNK, size - offset), 15000);
        out.set(piece, offset);
        await ask();
        if (progress && (offset / CHUNK) % every === 0) progress(offset, size);
      }
      const done = await link.waitForLine(/^\[sdget\] (done|FAILED)\b.*$/, 15000);
      if (!done || done[1] !== "done") throw new Error("The device reports: " + (done ? done[0].replace("[sdget] ", "") : "no ending"));
      const crc = (done[0].match(/crc ([0-9a-f]+)/) || [])[1];
      const mine = hex32(crc32(out));
      if (crc !== mine) throw new Error(`Checksum mismatch (device ${crc}, received ${mine}). Try again.`);
      if (progress) progress(size, size);
      return out;
    });
  }

  // The first `bytes` of a file, to tell what it is: a whole one takes minutes. Null: a firmware from before 0.9.12, which cannot be stopped
  // half-way (it takes any byte as the page asking for more).
  async fileStart(path, bytes, progress) {
    if (fromBeforeOwnNumbers(this) || compareVersions(this.version, FIRST_VERSION_THAT_STOPS) < 0) return null;
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`f${path}\n`);
      const ready = await link.waitForLine(/^\[sdget\] (ready (\d+)|.*)$/, 20000);
      if (!ready) throw new Error("The device did not answer.");
      if (!ready[2]) throw new Error("The device said: " + ready[0].replace("[sdget] ", ""));
      const size = Number(ready[2]), pieces = Math.ceil(Math.min(bytes, size) / CHUNK), out = new Uint8Array(Math.min(pieces * CHUNK, size));
      for (let i = 0; i < Math.min(CREDITS_IN_FLIGHT, pieces); i++) await link.write("n");
      for (let i = 0; i < pieces; i++) {
        out.set(await link.readExact(Math.min(CHUNK, size - i * CHUNK), 15000), i * CHUNK);
        if (i + CREDITS_IN_FLIGHT < pieces) await link.write("n");
        if (progress && i % 8 === 0) progress(i, pieces);
      }
      if (out.length < size) await link.write("x");   // enough: the device stops
      if (!(await link.waitForLine(/^\[sdget\] (done|FAILED)\b.*$/, 8000))) throw new Error("The device did not answer.");
      return out;
    });
  }

  // Which mods are installed (firmware board_mods.h): {pet, ezgotchi, replay}, after doing `command` ("11": Tap to pet on, "20": Ezgotchi off).
  // null: a firmware without mods; replay undefined: one from before that mod.
  async mods(command = "") {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`*${command}\n`);
      const said = await link.waitForLine(/^\[mods\] pet=(\d) ezgotchi=(\d)(?: replay=(\d))?/, 2500);
      return said && { pet: said[1] === "1", ezgotchi: said[2] === "1", replay: said[3] && said[3] === "1" };
    });
  }

  // The mods the player added (firmware card_mods.cpp): [{id, on, used, fit, crashed, bytes, sha, file, name, author, version, about, clash}], used: in the running
  // game now, fit: mod_file.h ModFit, clash: the mod it clashes with. null: a firmware without them, the Pix's or the Smart's app, or a game that takes none.
  async cardMods() {
    const link = this.link;
    return link.exclusive(async () => {
      for (let tries = 0; tries < 2; tries++) {
        link.discardInput();
        await link.write("*3\n");
        const mods = [], until = Date.now() + 15000;   // (it reads every file)
        while (Date.now() < until) {
          const line = await link.readLine(until - Date.now());
          if (line === null) break;
          const mod = line.match(/^\[mod\] id=(\d+) on=(\d) used=(\d) fit=(\d+) crash=(\d) bytes=(\d+) sha=([0-9a-f]{64}) ([^|]*)\|([^|]*)\|([^|]*)\|([^|]*)\|([^|]*)\|([^|]*)$/);
          if (mod) {
            mods.push({ id: Number(mod[1]), on: mod[2] === "1", used: mod[3] === "1", fit: Number(mod[4]), crashed: mod[5] === "1", bytes: Number(mod[6]), sha: mod[7], file: mod[8], name: mod[9], author: mod[10], version: mod[11], about: mod[12], clash: mod[13] });
            continue;
          }
          const end = line.match(/^\[mod\] end: (-?\d+)/);
          if (end) await link.waitForLine(/^\[mods\] pet=/, 2000);   // how the firmware's own two stand ends every answer: left behind, it is taken for the next one's
          if (end && Number(end[1]) < 0) return null;
          if (end && Number(end[1]) === mods.length) return mods;
          if (end) break;   // a line was lost on the way: once more
          if (/^\[mods\] pet=/.test(line)) return null;   // only the firmware's own two
        }
      }
      return null;
    });
  }

  // true, or why not.
  async switchCardMod(id, on) {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`*4${on ? 1 : 0}${id}\n`);
      const said = await link.waitForLine(/^\[mod\] \d+ (?:(on|off)\b.*|no: (.*))$/, 15000);
      if (!said) return "The device did not answer. Try again.";
      await link.waitForLine(/^\[mods\] pet=/, 2000);
      return said[1] ? true : said[2];
    });
  }

  // The running game starts again when its mods were switched. true: it does.
  async restartForMods() {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write("*5\n");
      const said = await link.waitForLine(/^\[mod\] restart=(\d)/, 15000);
      if (said && said[1] === "0") await link.waitForLine(/^\[mods\] pet=/, 2000);
      return !!said && said[1] === "1";
    });
  }

  async remove(path) {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`E${path}\n`);
      // The answer names the file. One that names another is a late answer to an earlier delete, not to this one.
      const name = path.replace(/[^\x20-\x7e]/g, "").trim(), until = Date.now() + 10000;   // (as readLine gives a line)
      let reply;
      do reply = await link.waitForLine(/^\[sdrm\] (.*)$/, until - Date.now());
      while (reply && / \//.test(reply[1]) && !reply[1].endsWith(" " + name));
      if (!reply) throw new Error("The device did not answer.");
      if (!/^deleted /.test(reply[1])) throw new Error("The device said: " + reply[1]);
    });
  }

  // ---- the whole card (the file browser, 25 November) ----

  // Every file and folder on the card: [{type: "dir"|"file", path, size}] (firmware 1.2.x of 25 November on: serial l).
  // onEntry is told about each as it arrives.
  async listAll(onEntry = () => {}) {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      const record = requestRecord(link, "l", "the card's file list");
      try {
        await link.write("l\n");
        const entries = [];
        let silent = 0, unreadable = false;
        while (silent < 4) {
          const line = await link.readLine(5000);
          if (line === null) { silent++; continue; }
          silent = 0;
          let m;
          const before = entries.length;
          // A card is in the slot but the device cannot read its files (firmware 0.9.5 on: the line before "no card"). error.cardUnreadable
          // tells the page, which then does not ask for a card that is already there.
          if (/^\[ls\] card unreadable/.test(line)) { unreadable = true; continue; }
          if (/^\[ls\] no card/.test(line)) {
            const error = new Error(unreadable ? "The device cannot read its microSD card." : "The device has no microSD card in it.");
            error.cardUnreadable = unreadable;
            throw error;
          }
          if ((m = line.match(/^\[ls\] dir (.+)$/))) entries.push({ type: "dir", path: m[1], size: 0 });
          else if ((m = line.match(/^\[ls\] (\d+) (.+)$/))) entries.push({ type: "file", path: m[2], size: Number(m[1]) });
          if (entries.length > before) { onEntry(entries.at(-1)); continue; }
          if ((m = line.match(/^\[ls\] end:(?: (\d+) files)?/))) {
            // The device says how many files it listed: fewer here means lines were lost on the way. The page goes on with what came,
            // as before; the console says so.
            const arrived = entries.filter((e) => e.type === "file").length;
            if (m[1] !== undefined && Number(m[1]) !== arrived) record.failed(new Error(`the device listed ${m[1]} files and ${arrived} arrived`), [this.recordNote]);
            else record.drop();
            return entries;
          }
        }
        throw new Error("The device did not list its card. It may need an update: see step 1.");
      } catch (error) {
        record.failed(error, [this.recordNote]);
        throw error;
      }
    });
  }

  // Renames or moves a file or folder (serial m). Folders the new place needs are made.
  async move(from, to) {
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write(`m${from},${to}\n`);
      const reply = await link.waitForLine(/^\[sdmv\] (.*)$/, 15000);
      if (!reply) throw new Error("The device did not answer.");
      if (!/^moved /.test(reply[1])) throw new Error("The device said: " + reply[1]);
    });
  }

  // Sets the board clock (RTC) to this computer's time when it is wrong or was never set (the owner, 27 November: the files the PC copies
  // over USB are dated by it). Serial t reads it and t<year> <month> <day> <hour> <minute> <second> sets it; the board keeps local time, as
  // its own Set time does. Firmware before 1.2.0 is left alone (its t may not be the clock). Returns what happened, for the log.
  async syncClock() {
    if (!this.version || !this.atLeastEarly("1.2.0")) return "firmware too old";
    const link = this.link;
    return link.exclusive(async () => {
      link.discardInput();
      await link.write("t\n");
      const read = await link.waitForLine(/^\[time\] (\d{4})-(\d\d)-(\d\d) (\d\d):(\d\d):(\d\d)\s+valid (\d)/, 4000);
      if (!read) return "no answer";
      const n = read.slice(1).map(Number);
      const board = new Date(n[0], n[1] - 1, n[2], n[3], n[4], n[5]);
      const off = Math.round((board - Date.now()) / 1000);
      if (n[6] === 1 && Math.abs(off) <= 2) return `already right (${off} s)`;
      const now = new Date();
      const pad = (v) => String(v).padStart(2, "0");
      await link.write(`t${now.getFullYear()} ${now.getMonth() + 1} ${now.getDate()} ${now.getHours()} ${now.getMinutes()} ${now.getSeconds()}\n`);
      const set = await link.waitForLine(/^\[time\] set .*: (ok|refused)/, 4000);
      const when = `${now.getFullYear()}-${pad(now.getMonth() + 1)}-${pad(now.getDate())} ${pad(now.getHours())}:${pad(now.getMinutes())}:${pad(now.getSeconds())}`;
      return set ? `set to ${when}: ${set[1]} (was ${n[6] === 1 ? off + " s off" : "never set"})` : "set sent, no answer";
    });
  }
}
