"""Puts the built firmware into webapp/firmware/, with the manifest the web app's Install button reads.

    python tools/webapp_release.py            every device
    python tools/webapp_release.py lcd154     only the Touch-LCD-1.54 (its folder firmware/lcd154)

Run it after tools/build.py (and tools/build.py --board lcd154, whose builds are in build/<app>_lcd154).
A build made for the other device is refused, and so are two devices with different version numbers: the page knows one number. Raise the number in firmware/tama/src/app/version.h first: the page only sees that number.
Write what is new in tools/release_note.txt, a sentence or two: the page shows it under the new version's number. A link in it: [words](https://...).
A Smart build with code generated from a dump (tools/build.py smart --speed-files) is refused.
"""
import hashlib
import json
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
DEST = os.path.join(ROOT, "webapp", "firmware")
# name in the release -> (build output, where it goes in the chip; firmware/tama/partitions.csv)
IMAGES = {
    "bootloader": ("tama/tama.ino.bootloader.bin", 0x0),
    "partitions": ("tama/tama.ino.partitions.bin", 0x8000),
    "tama": ("tama/tama.ino.bin", 0x10000),
    "meets": ("meets/tama.ino.bin", 0x610000),
    "pix": ("pix/pix.ino.bin", 0xB10000),
    "smart": ("smart/smart.ino.bin", 0x310000),
}
LCD154_IMAGES = {
    "bootloader": ("tama_lcd154/tama.ino.bootloader.bin", 0x0),
    "partitions": ("tama_lcd154/tama.ino.partitions.bin", 0x8000),
    "tama": ("tama_lcd154/tama.ino.bin", 0x10000),
    "meets": ("meets_lcd154/tama.ino.bin", 0x610000),
    "pix": ("pix_lcd154/pix.ino.bin", 0xB10000),
    "smart": ("smart_lcd154/smart.ino.bin", 0x310000),
}
# the page's name for a device (webapp/js/devices.js) -> (its images, its folder in webapp/firmware)
DEVICES = {"amoled216": (IMAGES, ""), "lcd154": (LCD154_IMAGES, "lcd154")}
LCD154_MARK = b" for LCD-1.54"  # in the version line of the 1.54's apps (console.cpp of the Tamagotchi app, board_files.cpp of the others)


def release(device, version, note):
    images, folder = DEVICES[device]
    dest = os.path.join(DEST, folder) if folder else DEST
    loaded = {}
    for name, (source, _) in images.items():  # all read and checked before anything is written
        path = os.path.join(BUILD, *source.split("/"))
        data = open(path, "rb").read()
        if name == "smart" and (b"code: with speed files" in data or b"code: own\0" not in data):
            sys.exit("%s has code generated from a dump in it, or is an old build: nothing was released (python tools/build.py smart)" % path)
        if name not in ("bootloader", "partitions") and (LCD154_MARK in data) != (device == "lcd154"):
            sys.exit("%s is not a build for the %s: nothing was released" % (path, device))
        if name in ("tama", "meets"):
            if version.encode() + b"\0" not in data:
                sys.exit("%s is not version %s (firmware/tama/src/app/version.h): build it again" % (path, version))
        loaded[name] = data
    os.makedirs(dest, exist_ok=True)
    files = {}
    for name, data in loaded.items():
        with open(os.path.join(dest, name + ".bin"), "wb") as f:
            f.write(data)
        files[name + ".bin"] = {"bytes": len(data), "md5": hashlib.md5(data).hexdigest()}
    manifest = {"version": version, "built": time.strftime("%Y-%m-%d %H:%M"), "device": device, "note": note,
                "offsets": {name: "0x%x" % offset for name, (_, offset) in images.items()}, "files": files}
    with open(os.path.join(dest, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)
    print("webapp/firmware/%s holds release" % folder, version, "-", ", ".join(files))


def main():
    wanted = sys.argv[1:] or list(DEVICES)
    if any(device not in DEVICES for device in wanted):
        sys.exit("devices: " + ", ".join(DEVICES))
    version = open(os.path.join(ROOT, "firmware", "tama", "src", "app", "version.h")).read().split('"')[1]
    with open(os.path.join(ROOT, "tools", "release_note.txt"), encoding="utf-8") as f:
        note = f.read().strip()
    for device in wanted:
        release(device, version, note)
    for device, (_, folder) in DEVICES.items():
        path = os.path.join(DEST, folder, "manifest.json")
        if not os.path.exists(path):
            print("NOT READY TO PUBLISH: no release for the", device)
        elif json.load(open(path))["version"] != version:
            print("NOT READY TO PUBLISH: the %s is still at version %s" % (device, json.load(open(path))["version"]))


if __name__ == "__main__":
    main()
