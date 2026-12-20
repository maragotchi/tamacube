"""Puts the built firmware into webapp/firmware/, with the manifest the web app's Install button reads.

    python tools/webapp_release.py            every device
    python tools/webapp_release.py lcd154     only the Touch-LCD-1.54 (its folder firmware/lcd154)

Run it after tools/build.py (and tools/build.py --board lcd154, whose builds are in build/tama_lcd154 and build/meets_lcd154).
A build made for the other device is refused, and so are two devices with different version numbers: the page knows one number. Raise the number in firmware/tama/src/app/version.h first: the page only sees that number.
Write what is new in tools/release_note.txt, a sentence or two: the page shows it under the new version's number.
The Smart app is included when it has been built (tools/smart/README.md), but never committed: it contains code generated from a
Smart dump, and .gitignore keeps webapp/firmware/smart.bin out (the same rule as prebuilt/smart.bin).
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
    # Built from code made from a Smart dump: written by your own copy of the page only. The repository's .gitignore keeps
    # webapp/firmware/smart.bin out, and the page installs without it where it is missing.
    "smart": ("smart/smart.ino.bin", 0x310000),
}
LCD154_IMAGES = {
    "bootloader": ("tama_lcd154/tama.ino.bootloader.bin", 0x0),
    "partitions": ("tama_lcd154/tama.ino.partitions.bin", 0x8000),
    "tama": ("tama_lcd154/tama.ino.bin", 0x10000),
    "meets": ("meets_lcd154/tama.ino.bin", 0x610000),
}
# the page's name for a device (webapp/js/devices.js) -> (its images, its folder in webapp/firmware)
DEVICES = {"amoled216": (IMAGES, ""), "lcd154": (LCD154_IMAGES, "lcd154")}
LCD154_MARK = b" for LCD-1.54"  # in the version line of the 1.54's apps (firmware/tama/src/app/console.cpp)


def release(device, version, note):
    images, folder = DEVICES[device]
    dest = os.path.join(DEST, folder) if folder else DEST
    loaded = {}
    for name, (source, _) in images.items():  # all read and checked before anything is written
        path = os.path.join(BUILD, *source.split("/"))
        if name == "smart" and not os.path.exists(path):
            continue
        data = open(path, "rb").read()
        if name in ("tama", "meets"):
            if (LCD154_MARK in data) != (device == "lcd154"):
                sys.exit("%s is not a build for the %s: nothing was released" % (path, device))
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
