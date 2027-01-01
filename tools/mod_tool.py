"""Makes and checks mod files (.tmod) for Tamacube. docs/MODS.md says what they are and has the format.

    python tools/mod_tool.py make original.bin changed.bin -o MyMod.tmod --name "My mod" --author "Me" --about "One line about it"
                                     the differences between the two files become the mod. A second version of the game in the same
                                     mod: --also original2.bin changed2.bin (up to 8 in all)
    python tools/mod_tool.py show MyMod.tmod [game.bin]
                                     what is in it, whether it is on the verified list, and whether it fits a game file
    python tools/mod_tool.py verify MyMod.tmod
                                     puts a mod we have tested on the web page's list of verified ones (webapp/mods/), with its id. It is
                                     verified once that is on the main branch

The original must be the game as it was dumped or patched, best without anybody's save. Changes where the game keeps its saves are refused.
Needs Python 3.8 and nothing else.
"""
import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIST = os.path.join(ROOT, "webapp", "mods", "verified.json")
PIECE, BUDGET, HEAD_MAX = 65536, 256 * 1024, 16 * 1024
# reset vector -> (device, title, where the vector is, where the game's flash begins): firmware/tama/src/app/romcard.cpp ROM_PROFILES
# webapp/js/mod-maker.js makes the same files in the browser: change both
GAMES = {0x024FDFE6: ("ps", "P's", 0x400000, 0x2000000), 0x024CA8FE: ("idl", "iD L", 0x400000, 0x2000000),
         0x024CAA72: ("idl", "iD L E", 0x400000, 0x2000000), 0x024CA942: ("idl", "iD", 0x400000, 0x2000000),
         0x024BD18A: ("idl-15", "iD L 15th", 0x400000, 0x2000000), 0x024C14F6: ("idl-spacey", "Spacey", 0x400000, 0x2000000),
         0x024F6256: ("4u", "4U+", 0x400000, 0x2000000), 0x024C680A: ("4u-plain", "4U", 0x400000, 0x2000000),
         0x00C907FA: ("id", "iD", 0, 0xC00000), 0x00C939EA: ("id-melody", "iD Melody", 0, 0xC00000),
         0x00C2F0EC: ("plus-color", "Plus Color", 0, 0xC00000), 0x00C4215E: ("plus-color-hexa", "Hexagontchi", 0, 0xC00000),
         0x02119334: ("mix", "m!x 20th", 0, 0x2000000), 0x0211C794: ("mix", "m!x Dream V1", 0, 0x2000000),
         0x0211DC7C: ("mix", "m!x Dream V2", 0, 0x2000000),
         0x02131190: ("mix", "m!x Gift", 0, 0x2000000), 0x02112D94: ("mix", "m!x Melody", 0, 0x2000000),
         0x0211D2D8: ("mix", "m!x Sanrio", 0, 0x2000000), 0x02112D78: ("mix", "m!x Spacy", 0, 0x2000000)}
MEETS_WORD = 0x49495053
# where each game saves: mod_file.h modInSaveArea has the same table
SAVES = {**{d: (0, 0x20000) for d in ("ps", "4u", "4u-plain", "idl", "idl-15", "idl-spacey")},
         **{d: (0x3D0000, 0x400000) for d in ("id", "id-melody")}, **{d: (0x3F0000, 0x400000) for d in ("plus-color", "plus-color-hexa")},
         "mix": (0x7F0000, 0x800000), "meets": (0x570000, 0x800000)}
FOUR_MB = ("id", "id-melody", "plus-color", "plus-color-hexa")


def stop(text):
    sys.exit("mod_tool: " + text)


def game_of(data, path):
    """(device, title, offset of its reset code) of a game file."""
    for at in (0x400000, 0):
        if at + 4 > len(data):
            continue
        word = struct.unpack_from("<I", data, at)[0]
        if word == MEETS_WORD and at == 0:
            return "meets", "Meets / On / Some", 0
        game = GAMES.get(word)
        if game and game[2] == at:
            return game[0], game[1], word - game[3]
    stop(f"{path}: not a game mods can be made for (the colour games from the Plus Color to the m!x, Meets, On and Some)")


def read_game(path):
    data = open(path, "rb").read()
    device, title, code = game_of(data, path)
    return data[:0x400000] if device in FOUR_MB else data, device, title, code


def differences(old, new, device):
    """[(offset, length)] of the bytes that differ, each inside one 64 KB piece."""
    lo, hi = SAVES[device]
    runs, at = [], 0
    while at < len(old):
        step = 4096 if old[at:at + 4096] == new[at:at + 4096] else 0
        if step:
            at += step
            continue
        for i in range(at, min(at + 4096, len(old))):
            if old[i] == new[i]:
                continue
            if lo <= i < hi:
                stop(f"the files differ at {i:06x}, where the game keeps its saves. Make both from the same file, without playing in between")
            if runs and i - runs[-1][1] <= 4 and i // PIECE == runs[-1][0] // PIECE:
                runs[-1][1] = i + 1
            else:
                runs.append([i, i + 1])
        at += 4096
    return [(a, b - a) for a, b in runs]


def held_as_pages(data, device, piece):
    """The device keeps a Meets', an On's and a Some's pieces from 3 MB up as single pages when they are not full (romcard.cpp takeAsPages): no mod goes there."""
    if device != "meets" or piece < 0x30:
        return False
    blank = [data[at:at + 4096] == b"\xff" * 4096 for at in range(piece * PIECE, (piece + 1) * PIECE, 4096)]
    return any(blank) and not all(blank)


def variant(original, changed):
    (old, device, title, code), (new, device2, _, code2) = read_game(original), read_game(changed)
    if (device, code, len(old)) != (device2, code2, len(new)):
        stop(f"{original} and {changed} are not the same game")
    changes = differences(old, new, device)
    if not changes:
        stop(f"{original} and {changed} are the same")
    for offset, _ in changes:
        if held_as_pages(old, device, offset // PIECE):
            stop(f"{offset:06x} is in a part of a Meets, On or Some that mods cannot change: above 300000 only full 64 KB pieces and empty ones can be")
    lo, hi = SAVES[device]
    checks = [(code & ~0xFFF, 4096)]  # the reset code: which game, and which version
    for offset, _ in changes:         # and the surroundings of the first changes
        block = (offset & ~0xFF, 256)
        bytes_ = old[block[0]:block[0] + 256]
        if len(checks) < 8 and len(bytes_) == 256 and bytes_.count(0xFF) < 200 and block not in checks and not (block[0] < hi and block[0] + 256 > lo):
            checks.append(block)
    crc = lambda e: struct.pack("<III", e[0], e[1], zlib.crc32(old[e[0]:e[0] + e[1]]))
    print(f"{title}: {len(changes)} changes, {sum(n for _, n in changes)} bytes")
    fills = {a // PIECE for a, _ in changes if old[a // PIECE * PIECE:(a // PIECE + 1) * PIECE] == b"\xff" * PIECE}
    return device, checks, changes, b"".join(map(crc, checks + changes)), b"".join(new[a:a + n] for a, n in changes), fills


def text(value, size, what):
    raw = value.encode("ascii", "replace")
    if len(raw) >= size or not re.fullmatch(rb"[ -{}~]*", raw) or raw != value.encode("utf-8"):
        stop(f"{what}: at most {size - 1} plain letters, digits and signs, and no |")
    return raw.ljust(size, b"\0")


def build(variants, name, author, about, version):
    head_bytes = 160 + sum(24 + len(v[3]) for v in variants)
    if head_bytes > HEAD_MAX:
        stop(f"too many separate changes ({sum(len(v[2]) for v in variants)}; about 1300 fit)")
    tables, data = b"", b""
    for device, checks, changes, entries, bytes_, _ in variants:
        tables += device.encode().ljust(16, b"\0") + struct.pack("<HHI", len(checks), len(changes), head_bytes + len(data)) + entries
        data += bytes_
    if len(data) > BUDGET:
        stop(f"{len(data) // 1024} KB of changes: at most {BUDGET // 1024} KB fit")
    # card_mods.cpp: the file and the empty 64 KB parts it fills stay in memory together
    cost = max(len(v[5]) for v in variants) * PIECE + head_bytes + len(data)
    if cost > BUDGET + HEAD_MAX:
        stop(f"this mod would take {cost // 1024} KB of the device's memory, at most {(BUDGET + HEAD_MAX) // 1024} KB fit: it fills "
             f"{max(len(v[5]) for v in variants)} empty 64 KB parts of the game")
    if cost > 32 * 1024:
        print(f"note: it takes {cost // 1024} KB of the device's memory. A mod above 32 KB stays out of the largest games")
    head = b"TMOD" + struct.pack("<BBHIII", 1, len(variants), 0, head_bytes, head_bytes + len(data), zlib.crc32(data))
    head += text(name, 28, "--name") + text(author, 28, "--author") + text(about, 48, "--about") + text(version, 12, "--version")
    return head.ljust(160, b"\0") + tables + data


def read_mod(path):
    raw = open(path, "rb").read()
    if len(raw) < 160 or raw[:4] != b"TMOD" or len(raw) != struct.unpack_from("<I", raw, 12)[0]:
        stop(f"{path}: not a mod file, or a damaged one")
    return raw


def word(raw, at, size):
    return raw[at:at + size].split(b"\0")[0].decode("ascii")


def mod_hash(raw):
    return hashlib.sha256(raw).hexdigest()


def read_list():
    return json.load(open(LIST, encoding="utf-8")) if os.path.exists(LIST) else []


def make(a):
    variants = [variant(a.original, a.changed)] + [variant(*pair) for pair in a.also or []]
    if len(variants) > 8:
        stop("at most 8 versions")
    raw = build(variants, a.name, a.author, a.about, a.version)
    open(a.o, "wb").write(raw)
    print(f"{a.o}: {len(raw)} bytes")


def show(a):
    body = read_mod(a.mod)
    print(f"{word(body, 20, 28)} {word(body, 124, 12)}\n  by {word(body, 48, 28)}\n  {word(body, 76, 48)}")
    print("  Tamacube Verified" if any(m["sha256"] == mod_hash(body) for m in read_list()) else "  Unverified")
    game = read_game(a.game) if a.game else None
    at, fits = 160, None
    for _ in range(body[5]):
        checks, changes, data = struct.unpack_from("<HHI", body, at + 16)
        entries = [struct.unpack_from("<III", body, at + 24 + 12 * i) for i in range(checks + changes)]
        size = sum(e[1] for e in entries[checks:])
        print(f"  for {word(body, at, 16)}: {changes} changes, {size} bytes")
        if game and game[1] == word(body, at, 16) and all(zlib.crc32(game[0][o:o + n]) == c for o, n, c in entries):
            fits = True
        at += 24 + 12 * len(entries)
    if game:
        print(f"  {'fits' if fits else 'does NOT fit'} {a.game} ({game[2]})")


def verify(a):
    raw = read_mod(a.mod)
    name = word(raw, 20, 28)
    file = re.sub(r"[^A-Za-z0-9]+", "-", name).strip("-") + ".tmod"
    devices, at = [], 160
    for _ in range(raw[5]):
        devices.append(word(raw, at, 16))
        at += 24 + 12 * sum(struct.unpack_from("<HH", raw, at + 16))
    entry = {"file": file, "name": name, "author": word(raw, 48, 28), "about": a.about or word(raw, 76, 48), "version": word(raw, 124, 12),
             "devices": sorted(set(devices)), "bytes": len(raw), "sha256": mod_hash(raw)}
    picture = file[:-5] + ".png"   # put it there yourself: 512 x 512, the game's screen with every dot 4 x 4
    if os.path.exists(os.path.join(os.path.dirname(LIST), picture)):
        entry["picture"] = picture
    entries = [m for m in read_list() if m["file"] != file] + [entry]
    os.makedirs(os.path.dirname(LIST), exist_ok=True)
    open(os.path.join(os.path.dirname(LIST), file), "wb").write(raw)
    open(LIST, "w", encoding="utf-8", newline="\n").write(json.dumps(sorted(entries, key=lambda m: m["name"].lower()), indent=2) + "\n")
    print(f"webapp/mods/{file}: on the list of verified mods ({len(entries)} now)")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(required=True)
    c = s.add_parser("make"); c.set_defaults(run=make)
    c.add_argument("original"); c.add_argument("changed"); c.add_argument("-o", required=True)
    c.add_argument("--also", nargs=2, action="append"); c.add_argument("--name", required=True); c.add_argument("--author", required=True)
    c.add_argument("--about", default=""); c.add_argument("--version", default="1.0")
    c = s.add_parser("show"); c.set_defaults(run=show); c.add_argument("mod"); c.add_argument("game", nargs="?")
    c = s.add_parser("verify"); c.set_defaults(run=verify); c.add_argument("mod"); c.add_argument("--about", default="", help="a longer line for the web page than the 47 letters a mod file holds")
    a = p.parse_args()
    a.run(a)


if __name__ == "__main__":
    main()
