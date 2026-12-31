// Links the board to the in-page partners (partner.js): puts the board in USB link mode, sees when its game is on the link screen and when it calls, and passes
// the link records on until the exchange is over.
import { FrameParser, encodeFrames, RECORD_SIZE } from "./link-frames.js";
import { everyBeat } from "./link-clock.js";
import { GAME_PLUS_COLOR, GAME_ID_L, GAME_PS } from "./partner.js";

// What a record holds (firmware core/link_esp.c): an infrared byte or pulse, or something about the two clocks (heartbeats, offsets, the end).
const RECORD_TYPE = 5, INFRARED = 0, END = 6;

// How far ahead of the other side each may run and how long link records are held before they are played, per game (the board's GAME_CONFIGS
// rows, app/game.cpp): iD L's connect handshake is tight, Plus Color's pulse protocol is looser.
const TOLERANCES = { [GAME_PLUS_COLOR]: [25000, 45000], [GAME_ID_L]: [4000, 8000], [GAME_PS]: [4000, 8000] };

const ANSWER_MS = 3000;
const PICTURE_MS = 5000;      // no picture for this long: the board is busy (a menu of its own is open), ask again later
const PORT_SEEN_MS = 5000;    // the game's infrared port was open this recently: its link screen is up or close by
const PRESS_AFTER_MS = 500, PRESS_AGAIN_MS = 4000;
const LOOK_AFTER_B_MS = 2500; // no picture right after B: the exchange begins then, and a picture takes the board's time
// In the game's own time, for which the longest pause inside a good link is 1.1 s.
const DONE_AFTER_S = 1.3, FAILED_AFTER_S = 3;
const LEAVE_AFTER_S = 6;      // the game leaves its infrared port open for a moment after a link: back on the radio before that, the board would start its Wi-Fi
const PROGRESS_MS = 100;
const SEARCHING = 200;        // P's: bytes a friend may have sent while the host is still looking for the others (each answer to a call is 36)

const latin1 = new TextDecoder("latin1");
const PICTURE_MARK = [...new TextEncoder().encode("[lcd] ")];

function join(a, b) {
  if (!a.length) return b;
  const out = new Uint8Array(a.length + b.length);
  out.set(a);
  out.set(b, a.length);
  return out;
}

// Where the first infrared record is, -1 when there is none.
function firstInfrared(records) {
  for (let at = 0; at < records.length; at += RECORD_SIZE) if (records[at + RECORD_TYPE] === INFRARED) return at;
  return -1;
}

// A dialog box in the middle of the picture is mostly near-white (the Link menu and the "Waiting..." box).
function showsBox(shot, fraction) {
  let white = 0, total = 0;
  for (let y = 44; y < 84; y += 4) {
    for (let x = 20; x < 108; x += 4) {
      const p = shot.words[y * shot.width + x];
      const r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
      total++;
      if (r > 27 && g > 54 && b > 27) white++;
    }
  }
  return white > total * fraction;
}

// The screen on which a game waits for the other one: the white dialog with pink hearts (the Linking box has red ones, the Link menu none).
export function showsWaiting(shot) {
  if (!showsBox(shot, 0.3)) return false;   // (P's "PRESS B WHEN READY!" has a lot of text in its box)
  let pink = 0;
  for (let y = 68; y < 92; y++) {
    for (let x = 20; x < 110; x++) {
      const p = shot.words[y * shot.width + x];
      const r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
      if (r > 230 && g > 90 && g < 170 && b > 130 && b < 220) pink++;
    }
  }
  return pink > 40;
}

export class BoardLink {
  // link: the page's SerialLink, which the caller holds for itself. onLine: gets the board's lines of text.
  constructor(link, game, onLine) {
    this.link = link;
    this.game = game;
    this.onLine = onLine;
    this.parser = new FrameParser();
    this.raw = new Uint8Array(0);   // arrived and not looked at yet: a picture that is still coming in
    this.line = "";
    this.lines = [];
    this.askedPicture = 0;          // when the board was last asked for its picture (0: nothing asked)
    this.picture = null;
    this.usbSince = 0;
    this.portOpened = false;        // the board has said that its game opened the infrared port
    this.saysSo = false;            // it will say so (the port was closed when USB link mode came on)
  }

  // Takes everything that has arrived. Returns the link records; the lines of text go to onLine, a picture that was asked for to this.picture.
  take() {
    let bytes = join(this.raw, this.link.takeBytes());
    this.raw = new Uint8Array(0);
    if (!this.askedPicture) return this.read(bytes);
    // The picture is cut out first: its pixels are bytes of any value.
    const at = this.pictureAt(bytes);
    if (at < 0) return this.read(bytes);
    const header = latin1.decode(bytes.subarray(at, at + 24)).match(/^\[lcd\] (\d+) (\d+)#/);
    const start = header ? at + header[0].length : 0, size = header ? header[1] * header[2] * 2 : 0;
    if (!header || bytes.length < start + size) {
      this.raw = bytes.slice(at);
      return this.read(bytes.subarray(0, at));
    }
    this.askedPicture = 0;
    this.picture = { width: +header[1], height: +header[2], words: new Uint16Array(bytes.slice(start, start + size).buffer) };
    return this.read(join(bytes.slice(0, at), bytes.subarray(start + size)));
  }

  // The start of a picture in these bytes, also one that has only begun to arrive. -1: none.
  pictureAt(bytes) {
    for (let at = bytes.indexOf(PICTURE_MARK[0]); at >= 0; at = bytes.indexOf(PICTURE_MARK[0], at + 1)) {
      if (PICTURE_MARK.every((byte, i) => at + i >= bytes.length || bytes[at + i] === byte)) return at;
    }
    return -1;
  }

  read(bytes) {
    const { records, text } = this.parser.feed(bytes);
    this.line += latin1.decode(text);
    const lines = this.line.split("\n");
    this.line = lines.pop();
    for (const each of lines) {
      const line = each.replace(/[^\x20-\x7e]/g, "").trim();
      if (!line) continue;
      if (/^\[link\] USB serial bridge mode/.test(line)) this.portOpened = true;
      this.lines.push(line);
      if (!this.quiet) this.onLine(line);
    }
    return records;
  }

  // Sends a command and waits for the line that answers it. Returns the match, or null.
  async ask(command, pattern, ms = ANSWER_MS) {
    this.take();
    this.lines = [];
    await this.link.write(command);
    const end = performance.now() + ms;
    for (;;) {
      this.take();
      for (const line of this.lines) {
        const answer = line.match(pattern);
        if (answer) return answer;
      }
      if (this.link.closed) throw new Error("The device was unplugged.");
      const left = end - performance.now();
      if (left <= 0) return null;
      await this.link.waitForData(left);
    }
  }

  // USB link mode: from now on what the game sends by infrared comes here instead of going out by radio.
  async open() {
    this.link.discardInput();
    const [slack, lead] = TOLERANCES[this.game];
    const tolerance = await this.ask(`y${slack} ${lead}\n`, /^\[link\] slack (\d+) us, lead (\d+) us/);
    if (!tolerance || Number(tolerance[2]) !== lead) throw new Error("The device did not take the link settings. It has to be playing the game you want to link.");
    let mode = await this.ask("Y", /^\[link\] mode (.*)$/);   // (Y switches between the radio and USB)
    if (mode && !mode[1].startsWith("USB")) mode = await this.ask("Y", /^\[link\] mode (.*)$/);
    if (!mode) throw new Error("The device did not answer.");
    if (!mode[1].startsWith("USB")) throw new Error("Could not switch the device to USB link mode.");
    await this.portState();
  }

  // Once more after a link that failed: the radio and back closes the one that was open.
  async again() {
    const mode = await this.ask("YY", /^\[link\] mode (USB.*)$/);
    if (!mode) return this.open();
    await this.portState();
  }

  async portState() {
    this.usbSince = performance.now();
    this.portOpened = false;
    this.quiet = true;   // (its report is long)
    try {
      const report = await this.ask("Q", /^\[link\] up=(\d)/);
      this.saysSo = !!report && report[1] === "0";
      await this.link.waitForData(30);
      this.take();
    } finally { this.quiet = false; }
  }

  // Back to the radio. backOut: the game is still on its link screen, C takes it out of there.
  async close(backOut) {
    if (this.link.closed || !this.usbSince) return;
    this.askedPicture = 0;
    try {
      const mode = await this.ask("Y", /^\[link\] mode (.*)$/, 2000);
      if (mode && mode[1].startsWith("USB")) await this.ask("Y", /^\[link\] mode (.*)$/, 2000);
      if (backOut) await this.link.write("c");
    } catch (e) { /* the device is gone */ }
  }

  // The page is being closed: back to the radio without waiting for an answer.
  leave() {
    if (this.usbSince && !this.link.closed) this.link.write("Y").catch(() => {});
  }

  // Waits, for as long as it takes, until the game on the board calls by infrared. Returns the records that begin with its call, or null when `stopped()` or unplugged.
  // onScreen(true or false): the game has come to its link screen, or left it again. pressB: press B there (it starts the exchange; the P's owner does that).
  // The game's infrared port is open on that screen (in the Plus Color from the Link menu on), and a picture of the screen makes sure.
  async waitForCall(options) {
    let beats = 0;
    const endClock = everyBeat(() => { if (++beats % 5 === 0) this.link.wake(); });   // (in the background a page's own timers are too slow for a screen that is there for ten seconds)
    try { return await this.watchForCall(options); } finally { endClock(); }
  }

  async watchForCall({ stopped, onScreen, pressB }) {
    let lookAt = performance.now(), seenAt = -Infinity, there = false, looks = 0, misses = 0, pressAt = Infinity;
    this.picture = null;
    while (!stopped() && !this.link.closed) {
      const now = performance.now(), records = this.take(), call = firstInfrared(records);
      if (call >= 0) return records.slice(call);
      if (records.length || this.portOpened) seenAt = now;
      this.portOpened = false;
      if (this.picture) {
        const waiting = showsWaiting(this.picture), near = now - seenAt < PORT_SEEN_MS;
        this.picture = null;
        if (waiting) { looks++; misses = 0; }
        else if (++misses > 1 || !looks) looks = 0;   // (its hearts blink: one picture without them does not count)
        // Without the port to go by: the P's menus have screens that look alike, so there it has to stay for a while.
        if (!there && looks >= (this.game === GAME_PS && !near ? 5 : 1)) {
          there = true;
          pressAt = now + PRESS_AFTER_MS;
          onScreen(true);
        } else if (there && !looks) {
          there = false;
          pressAt = Infinity;
          onScreen(false);
        }
        lookAt = now + (there ? 1000 : near ? 200 : 700);
      } else if (this.askedPicture) {
        if (now - this.askedPicture > PICTURE_MS) { this.askedPicture = 0; lookAt = now + 1000; }
      } else if (pressB && now >= pressAt) {
        pressAt = now + PRESS_AGAIN_MS;
        lookAt = now + LOOK_AFTER_B_MS;
        await this.link.write("b");
      } else if (now >= lookAt && (!this.saysSo || seenAt > 0)) {
        this.askedPicture = now;
        await this.link.write("L");
      }
      await this.link.waitForData(40);
    }
    return null;
  }

  // Passes records between the board and the partners until the exchange is over. first: the board's call. Returns "linked", "failed", "stopped" or "unplugged".
  // A star: what the board sends goes to each partner, what a partner sends goes to the board only (each needs nobody but the host).
  // options: stopped(), onStart(), onFound(the partners the host invited; P's only), onProgress(0 to 1), onLinked()
  async exchange(partners, first, { stopped, onStart, onFound, onProgress, onLinked }) {
    const tap = globalThis.psRecordTap;   // development: set window.psRecordTap = (who, records) => ... to watch every record
    const lastSent = [];
    let taking = partners.slice(), records = first, linked = false, progressAt = 0, searched = partners.length === 1;
    const clock = () => taking[0].time();
    for (const partner of partners) partner.go();
    let infraredAt = clock();
    const send = (partner, index) => (sent) => {
      if (tap) tap("friend" + (index + 1), sent);
      if (firstInfrared(sent) >= 0) infraredAt = clock();
      lastSent[index] = sent.slice(-RECORD_SIZE);
      this.link.write(encodeFrames(sent)).catch(() => {});
    };
    partners.forEach((partner, index) => { partner.onRecords = send(partner, index); });
    const goHome = (partner) => {   // one the host did not invite: the board must not wait for its clock any more
      const bye = lastSent[partners.indexOf(partner)];
      partner.onRecords = () => {};
      if (bye) {
        bye.set([0, END, 0, 0], 4);
        this.link.write(encodeFrames(bye)).catch(() => {});
      }
      partner.stop();
    };
    onStart();
    try {
      for (;;) {
        if (records.length) {
          if (tap) tap("device", records);
          if (firstInfrared(records) >= 0) infraredAt = clock();
          for (const partner of taking) partner.feed(records);
          for (const partner of taking) partner.tick();   // answer at once: how fast a link goes is how fast the two answer each other
          if (!searched && partners.some((partner) => partner.exchanged()[0] > SEARCHING)) {   // the host has everybody it invited: those that answered its calls
            searched = true;
            taking = partners.filter((partner) => partner.exchanged()[0] > 0);
            partners.filter((partner) => !taking.includes(partner)).forEach(goHome);
            infraredAt = clock();
            onFound(taking);
          }
        }
        const broken = partners.find((partner) => partner.error);
        if (broken) throw broken.error;
        if (this.link.closed) return linked ? "linked" : "unplugged";
        if (stopped()) return linked ? "linked" : "stopped";
        const now = performance.now(), quiet = clock() - infraredAt;
        if (!linked && now - progressAt > PROGRESS_MS) {
          progressAt = now;
          onProgress(taking.reduce((sum, partner) => sum + partner.linkFraction(taking.length), 0) / taking.length);
        }
        if (!linked && quiet > DONE_AFTER_S && taking.every((partner) => partner.linkWhole(taking.length))) {
          linked = true;
          for (const partner of taking) partner.exchangeOver();
          onLinked();
        }
        if (linked ? quiet > LEAVE_AFTER_S : quiet > FAILED_AFTER_S) return linked ? "linked" : "failed";
        await this.link.waitForData(40);
        records = this.take();
      }
    } finally {
      for (const partner of partners) partner.onRecords = () => {};
    }
  }
}
