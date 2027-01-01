"""Copy a folder of Tamagotchi P's, iD L, iD, 4U, m!x or Meets / On / Some downloads onto the board's microSD card, sorted the way its download menu wants them.

    python tools/dlc_card.py --port COM9 "C:/path/to/Tamagotchi P's"                     copy everything that can be installed
    python tools/dlc_card.py --port COM9 --game idl "C:/path/to/Tamagotchi IDL"          the same for the iD L
    python tools/dlc_card.py --port COM9 --game id "C:/path/to/Tamagotchi iD"            the same for the iD
    python tools/dlc_card.py --port COM9 --game 4u --names dlc_names_4u.c "C:/path/to/Tamagotchi 4U"    the same for the 4U and 4U+
    python tools/dlc_card.py --port COM9 --game meets "C:/path/to/items"                 the same for the Meets, the On and the Some (mix: the m!x)
    python tools/dlc_card.py --port COM9 --dry-run "C:/path/to/Tamagotchi P's"           only say what it would do

The 4U's files are the record alone (.bin), named by a code. --names takes tamaemu's tools/dlc_names_4u.c for English names; without it, or
for an id it doesn't know, the item is called by its id. Its downloads also go round as pictures (.jpg) with the record behind them: the board
gets the record alone, called by the picture's file name.
The Meets and On's are the record alone too (.txt), named by a number, as most of the m!x's are: webapp/js/dlc-names.json has their English names.

A P's folder with a VDP+ pierce in it (a destination and its recipes) becomes one item. Exact duplicates, and what the game has no known
store for (iD L Happy Mail), are left out, as are programs made for another model. A file already
copied by an earlier run is not sent again.
"""
import argparse
import json
import os
import re
import struct
import sys
import tempfile
import time
import zlib

import boardlink

CATEGORY = {(0x81, 0x02): "Meals", (0x81, 0x0D): "Snacks", (0x81, 0x33): "Clothing", (0x81, 0x34): "Accessories", (0x81, 0x35): "Accessories",
            (0x81, 0x2A): "Items", (0x81, 0x1F): "Wallpapers", (0x94, 0x47): "Destinations"}
IDL_CATEGORY = {(0x81, 0x02, 1): "Meals", (0x81, 0x0C, 2): "Snacks", (0x81, 0x0D, 2): "Snacks", (0x81, 0x1F, 0): "Wallpapers", (0x81, 0x29, 0): "Seeds",
                (0x81, 0x29, 2): "Daily Items", (0x81, 0x2A, 1): "Items", (0x81, 0x33, 0): "Clothing", (0x81, 0x34, 0): "Accessories",
                (0x81, 0x35, 0): "Accessories", (0x94, 0x47, 2): "Destinations", (0x94, 0x5B, 1): "Games", (0x81, 0x51, 1): "Letters"}
ID_CATEGORY = {(0x01, 0x01, 1): "Meals", (0x01, 0x01, 3): "Snacks", (0x01, 0x04, 1): "Toys", (0x01, 0x06, 0): "Letters", (0x01, 0x07, 0): "Interior",
               (0x01, 0x02, 0): "Accessories", (0x02, 0x03, 1): "Outfits", (0x02, 0x03, 2): "Backdrops"}
FOURU_CATEGORY = {(0x81, 0x01, 1): "Meals", (0x81, 0x02, 1): "Meals", (0x81, 0x01, 2): "Snacks", (0x81, 0x0D, 2): "Snacks", (0x81, 0x1F, 0): "Interior",
                  (0x81, 0x33, 0): "Clothes", (0x81, 0x34, 0): "Accessories", (0x81, 0x35, 0): "Accessories", (0x94, 0x5B, 1): "Game Center",
                  (0x94, 0x5B, 2): "Door Icon", (0x94, 0x47, 2): "Door Icon", (0x94, 0x48, 3): "Characters"}
# The m!x, the Meets, the On and the Some, by the second byte of the type (the board tells the fridge's foods from the restaurant's).
SHOP_CATEGORY = {(0x81, 0x02): "Accessories", (0x81, 0x07): "Rooms", (0x81, 0x08): "Destinations"}
SHOP_GAMES = ("mix", "meets")
SHOP_NAMES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "webapp", "js", "dlc-names.json")
# 4U games tamaemu has no English name for, by the name in the record: their ids hold raw Shift-JIS, which is no use as a name.
FOURU_RECORD_NAME = {"\u30ed\u30fc\u30e9\u3063\u3061\u30b3\u30fc\u30c7": "Rolatchi Coordinate", "\u30c6\u30a3\u30fc\u30bf\u30a4\u30e0": "Tea Time",
                     "\u30cf\u30ed\u30a6\u30a3\u30f3\u30ca\u30a4\u30c8": "Halloween Night", "\u30dd\u30c3\u30d7\u30b3\u30fc\u30f3": "Popcorn",
                     "\u306f\u3044\u30c1\u30fc\u30ba\u2605": "Say Cheese", "\u3086\u3081\u306e\u30de\u30a4\u30db\u30fc\u30e0": "Dream My Home"}
CARD_FOLDER = {"ps": "/dlc", "idl": "/dlc_idl", "id": "/dlc_id", "4u": "/dlc_4u", "mix": "/dlc_mix", "meets": "/dlc_meets"}
# The model a download was made for, 16 bits at 0x4C (the board checks the same: firmware dlc.cpp, madeForAnother).
MODEL = {b"\x2d\xc0": "idl", b"\x8d\xc0": "ps", b"\x01\x01": "4u", b"\x02\x01": "mix", b"\x03\x01": "meets"}
MODEL_NAME = {"idl": "for the iD L", "ps": "for the P's", "4u": "for the 4U", "mix": "for the m!x", "meets": "for the Meets and On"}
PROGRESS_FILE = {"ps": ".dlc_card_done.json", "idl": ".dlc_card_idl_done.json", "id": ".dlc_card_id_done.json", "4u": ".dlc_card_4u_done.json",
                 "mix": ".dlc_card_mix_done.json", "meets": ".dlc_card_meets_done.json"}


def checksum_ok(b):
    return len(b) >= 3 and (sum(b[:-2]) & 0xFFFF) == (b[-2] << 8 | b[-1])


def stamp_card_ok(r):
    """A P's stamp card, by its three stamps: most cards that go round were put into English without a new sum."""
    if (r[0x4E], r[0x50], r[0x51]) != (0x81, 0x52, 3):
        return False
    at = 0x60
    for _ in range(3):
        at = r.find(b"TAMAGO", at)
        n = struct.unpack(">I", r[at + 0x48:at + 0x4C])[0] if 0 <= at <= len(r) - 0x4C else 0
        if not 0x60 <= n <= len(r) - at or not checksum_ok(r[at:at + n]):
            return False
        at += n
    return True


def extract(data):
    """The record inside a download, or None."""
    if data[:6] == b"TAMAGO":
        blob = data
    else:
        eoi = data.find(b"\xff\xd9")
        at = data.find(b"TAMAGO", eoi + 2 if eoi >= 0 else 0)
        if at < 0:
            return None
        blob = data[at:]
    declared = 0
    if len(blob) >= 0x4C:
        n = struct.unpack(">I", blob[0x48:0x4C])[0]
        if 0x60 <= n <= len(blob):
            declared = n
    if declared and (checksum_ok(blob[:declared]) or stamp_card_ok(blob[:declared])):
        return blob[:declared]
    for slack in range(17):
        c = len(blob) - slack
        if c >= 0x60 and c >= declared and checksum_ok(blob[:c]):
            return blob[:c]
    return None


def record_id(r):
    return r[0x34:0x48].split(b"\0")[0].decode("latin1")


def fouru_item_number(r):
    """The first run of two or more digits in the record's id: one digit would be the 4 of "t4u"."""
    m = re.search(r"\d{2,}", record_id(r))
    return int(m.group(0)) if m and int(m.group(0)) <= 0xFFFF else None


def fouru_label(r, english, file_stem):
    """English name, else a known record name, else the id if it is readable, else the file's own code."""
    rid = record_id(r)
    if (english or {}).get(rid):
        return english[rid]
    own = r[0x06:0x34].decode("utf-16-be", "replace").split("\0")[0].strip()
    own = re.sub(r"^DL_T4UA_", "", own)
    own = re.sub(r"\.jpg$", "", own, flags=re.I)
    if own in FOURU_RECORD_NAME:
        return FOURU_RECORD_NAME[own]
    return rid if rid and all(" " <= c <= "~" for c in rid) else file_stem


def load_names(path):
    """{id: English name} from tamaemu's dlc_names_4u.c."""
    with open(path, encoding="utf-8") as f:
        return dict(re.findall(r'\{ "([^"]+)", "([^"]+)" \}', f.read()))


def shop_names():
    """{id: English name} of the m!x's and the Meets / On / Some's."""
    with open(SHOP_NAMES, encoding="utf-8") as f:
        return json.load(f)


def kind_of(r, game):
    """'Meals', 'Games', ... , 'pierce' for a part of a VDP pierce, or None when the game has no known store for it."""
    typ, cat, flag = r[0x4E], r[0x50], r[0x51]
    if game == "idl":
        return IDL_CATEGORY.get((typ, cat, flag))
    if game == "id":
        if (typ, r[0x4F], flag) == (0x14, 0x02, 0x00):
            return None if len(r) <= 0x64 else "Games" if r[0x64] == 0x37 else "Destinations"
        return ID_CATEGORY.get((typ, r[0x4F], flag))
    if game == "4u":
        number = fouru_item_number(r)
        within = -1 if number is None else number % 1000
        if (typ, cat, flag) == (0x81, 0x2A, 1):
            if number is None:
                return None
            return "Coupon" if 601 <= within <= 749 else "Decorations" if 801 <= within <= 949 else "TamaDepa"
        if (typ, cat, flag) == (0x81, 0x29, 0):
            return "Bingo" if 301 <= within <= 449 else "Gashapon" if 601 <= within <= 749 else None
        return FOURU_CATEGORY.get((typ, cat, flag))
    if game in SHOP_GAMES:
        what = r[0x4F]
        if (typ, what) == (0x94, 0x02):
            return {1: "Games", 2: "Destinations"}.get(flag)
        if (typ, what) == (0x81, 0x01):
            if cat == 0x01:
                return "Snacks" if flag == 2 else "Meals"
            return {(0x02, 1): "Meals", (0x0D, 2): "Snacks"}.get((cat, flag))
        if (typ, what) == (0x81, 0x04):
            return "Items" if flag == 1 else None
        return SHOP_CATEGORY.get((typ, what))
    if typ == 0x94 and cat == 0x5B:
        return "Games" if flag == 1 else "pierce"
    if typ == 0x81 and cat == 0x29:
        return "Recipes" if r[0x34:0x41].startswith(b"idn_rec") else "pierce"
    if (typ, cat, flag) == (0x81, 0x52, 3):
        return "Stamp Cards"
    return CATEGORY.get((typ, cat))


def routines_called(r):
    """Whose own routines a program calls: 'idl', 'ps' or None for neither, by where its far calls (ext, ext, call) go. A P's program never
    calls the iD L's; an iD L program may call further up as well; one that calls neither runs on both."""
    maker = "ps" if r[0x50] == 0x5B and r[0x51] == 0x02 else None  # a Deco Pierce: the P's alone has one
    for at in range(0x60, len(r) - 5, 2):
        high, low, call = struct.unpack_from("<3H", r, at)
        if high >> 13 != 6 or low >> 13 != 6 or call >> 9 != 0x0E:
            continue
        to = (at + 4 + ((high >> 3 & 0x3FF) << 22 | (low & 0x1FFF) << 9 | (call & 0xFF) << 1)) & 0xFFFFFFFF
        if 0x400100 <= to < 0x400C00:
            return "idl"
        if 0x400C00 <= to < 0x402000:
            maker = "ps"
    return maker


def made_for_another(r, game):
    """'idl', 'ps', '4u', 'mix' or 'meets' when it is not for this game; None when it is, or its model is not known."""
    model = MODEL.get(r[0x4C:0x4E])
    if model is None or game == "id":
        return None
    if game in SHOP_GAMES:  # each other's things, but not each other's programs
        if model not in SHOP_GAMES:
            return model
        return model if model != game and (r[0x4E] == 0x94 or r[0x4F] == 0x08) else None
    if game == "4u":
        return model if model != "4u" else None
    if model in ("4u", "mix", "meets"):
        return model
    if game == "idl" and model == "ps" and (r[0x4E], r[0x50]) == (0x81, 0x29):
        return "ps"  # a recipe: seeds have the same numbers
    if r[0x4E] != 0x94:
        return None
    maker = routines_called(r)
    return maker if maker and maker != game else None


def picture_label(stem):
    """'fi00011_1-autumn-sports-bonus-item' -> 'Autumn Sports Bonus Item'."""
    name = re.sub(r"^[a-z]{2}\d{4,}_\d+[- _]*", "", stem, flags=re.I)
    name = re.sub(r"\s+", " ", re.sub(r"[-_]+", " ", name)).strip() or stem
    return safe(re.sub(r"(^|[ (])([a-z])", lambda m: m.group(1) + m.group(2).upper(), name))[:46].strip()


def safe(name):
    return re.sub(r'[<>:"/\\|?*]', "", name).strip(" .")


def pack_name(folder):
    """'aikatsu-dream-academy-vdp-plus' -> 'Aikatsu Dream Academy'."""
    name = re.sub(r"\(\d+\)$", "", folder)
    name = re.sub(r"[- ]?vdp\+?(-plus)?(-r\d+|-v\d+)?\s*$", "", name, flags=re.I)
    if name == name.lower():
        name = name.replace("-", " ").title()
    return safe(name) or safe(folder)


def is_destination(r):
    """Whether a P's record is a place for the door icon: the part of a VDP pierce that brings the rest."""
    return r[0x4E] == 0x94 and r[0x50] == 0x5B and r[0x51] != 1


def is_patch(r):
    """Whether it is one of the P's English patch files (or of those that restore Japanese): programs run one by one from the door icon."""
    return re.match(r"DL_iDNA_[ER]P\d+-F[12]\.jpg$", r[0x06:0x34].decode("utf-16-be", "replace").split("\0")[0]) is not None


def pierce_packs(root, parts):
    """{(folder, file name): the pierce's folder on the card, or None for a pierce that is there already} for the parts of VDP pierces, given as
    (folder, file name, record). A pierce is one destination with its recipes: what is in one folder, or, where a folder holds several of them,
    the files with one name before their "1-3", "2-3", "3-3"."""
    destinations, pierces, packs, known, taken = {}, {}, {}, set(), set()
    for folder, _, record in parts:
        destinations[folder] = destinations.get(folder, 0) + is_destination(record)
    for folder, entry, record in parts:
        own, stem = os.path.basename(os.path.abspath(folder)), safe(entry[:-4])
        base = re.sub(r"[-_ ]*\d-\d$", "", stem) or stem
        # (not "Downloads", with one pierce in it)
        whole = destinations[folder] == 1 and (folder != root or re.search("vdp|pierce", own, re.I) is not None)
        pierces.setdefault((folder, None if whole else base), (pack_name(own if whole else base), []))[1].append((entry, record))
    for (folder, _), (name, members) in pierces.items():
        content = frozenset(record for _, record in members)
        pack, n = None if content in known else name, 1
        while pack and pack.lower() in taken:  # two pierces with one name
            n += 1
            pack = "%s %d" % (name, n)
        known.add(content)
        if pack:
            taken.add(pack.lower())
        packs.update(((folder, entry), pack) for entry, _ in members)
    return packs


def plan(root, game, english=None, record_folder=None):
    """[(local path, card path)], the names file's text, and what was left out. Records taken out of pictures are written to `record_folder`."""
    files, names, items, seen, taken = [], [], [], set(), set()
    extensions = {"4u": (".bin", ".jpg", ".png"), "mix": (".jpg", ".txt"), "meets": (".jpg", ".txt")}.get(game, (".jpg",))
    left_out = {"no known store": 0, "damaged": 0, "duplicate": 0}
    for folder, subfolders, entries in os.walk(root):
        subfolders.sort(key=str.lower)
        for entry in sorted(entries, key=str.lower):
            if not entry.lower().endswith(extensions) or entry.startswith("_"):
                continue
            path = os.path.join(folder, entry)
            picture = game == "4u" and not entry.lower().endswith(".bin")
            with open(path, "rb") as f:
                data = f.read()
            if entry.lower().endswith(".txt") and data[:6] != b"TAMAGO":
                continue  # just a text, or a character's
            record = extract(data)
            if record is None:
                if not picture:  # (a picture without a download in it is just a picture)
                    left_out["damaged"] += 1
                continue
            if game != "ps" and record_id(record).startswith("DecoPierce"):  # VDP+ pierce parts: the P's alone (on the iD L they read as Seeds)
                left_out["for the P's"] = left_out.get("for the P's", 0) + 1
                continue
            other = made_for_another(record, game)
            if other:
                left_out[MODEL_NAME[other]] = left_out.get(MODEL_NAME[other], 0) + 1
                continue
            kind = kind_of(record, game)
            if kind is None:
                left_out["no known store"] += 1
                continue
            if kind == "pierce" and is_patch(record):
                kind = "Destinations"
            key = (folder if kind == "pierce" else None, record)  # a pierce is a duplicate only as a whole: two of them may share a recipe
            if key in seen:
                left_out["duplicate"] += 1
                continue
            seen.add(key)
            items.append((path, folder, entry, record, kind, picture))
    packs = pierce_packs(root, [(folder, entry, record) for _, folder, entry, record, kind, _ in items if kind == "pierce"])
    for path, folder, entry, record, kind, picture in items:
        if packs.get((folder, entry), "") is None:
            left_out["duplicate"] += 1
            continue
        stated = struct.unpack(">I", record[0x48:0x4C])[0]  # the board looks a name up over the length the record states: a few homemade ones state 2 bytes too few
        crc = zlib.crc32(record[:stated] if 0x60 <= stated <= len(record) else record) & 0xFFFFFFFF
        stem = safe(entry[:-4])
        if picture:
            stem = picture_label(stem)
            if record_folder:
                path = os.path.join(record_folder, "%08x.bin" % crc)
                with open(path, "wb") as f:
                    f.write(record)
        elif game in SHOP_GAMES:
            stem = (english or {}).get(record_id(record), stem)
        elif game == "4u":
            stem = safe(fouru_label(record, english, stem))
        if kind == "pierce":
            pack = packs[folder, entry]
            card = "%s/VDP Pierces/%s/%s" % (CARD_FOLDER[game], pack, safe(entry))
            part = re.search(r"(\d-\d)$", stem)
            label = "%s %s" % (pack, part.group(1)) if part else pack
        else:
            extension = ".bin" if picture else entry[-4:].lower()
            label = stem
            n = 1
            while (kind, label.lower()) in taken:  # two different items with one name: the card can only hold one of a file name
                n += 1
                label = "%s %d" % (stem, n)
            taken.add((kind, label.lower()))
            card = "%s/%s/%s%s" % (CARD_FOLDER[game], kind, label, extension)
        files.append((path, card))
        names.append("%08x\t%s\n" % (crc, label))
    return files, "".join(names), left_out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", help="the folder of downloads on this PC")
    ap.add_argument("--port", help="serial port of the board, e.g. COM9")
    ap.add_argument("--game", choices=sorted(CARD_FOLDER), default="ps", help="whose downloads these are")
    ap.add_argument("--names", help="4U: tamaemu's tools/dlc_names_4u.c, for English names")
    ap.add_argument("--dry-run", action="store_true", help="only say what would be copied")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as record_folder:
        copy(args, record_folder)


def copy(args, record_folder):
    files, names, left_out = plan(args.folder, args.game, load_names(args.names) if args.names else shop_names() if args.game in SHOP_GAMES else None, record_folder)
    counts = {}
    for _, card in files:
        c = card.split("/")[2]
        counts[c] = counts.get(c, 0) + 1
    print("to copy: %d files, %.1f MB" % (len(files), sum(os.path.getsize(p) for p, _ in files) / 1e6))
    for c in sorted(counts):
        print("  %-14s %d" % (c, counts[c]))
    print("left out:", left_out)
    if args.dry_run:
        return

    done_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), PROGRESS_FILE[args.game])
    done = set(json.load(open(done_path))) if os.path.exists(done_path) else set()
    temp = done_path + ".names"
    with open(temp, "w", encoding="utf-8", newline="\n") as f:
        f.write(names)
    s = boardlink.open_port(boardlink.choose_port(args.port))
    t0 = time.time()
    failed = 0
    todo = [x for x in files if x[1] not in done]
    for i, (path, card) in enumerate(todo):
        if boardlink.upload_file(s, path, card):
            done.add(card)
        else:
            failed += 1
            print("FAILED:", card)
            if failed >= 3:
                break
        if i % 20 == 0 or i == len(todo) - 1:
            print("%d of %d, %.0f s" % (i + 1, len(todo), time.time() - t0), flush=True)
            with open(done_path, "w") as f:
                json.dump(sorted(done), f)
    with open(done_path, "w") as f:
        json.dump(sorted(done), f)
    ok = not failed and boardlink.upload_file(s, temp, CARD_FOLDER[args.game] + "/names.txt")
    os.remove(temp)
    s.close()
    print("Done." if ok else "Not finished: run it again to carry on.")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
