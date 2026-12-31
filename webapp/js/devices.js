// The devices Tamacube runs on. The chip, its memory and its flash are the same on both. While it runs, the firmware tells them apart:
// the 1.54's says so in its version line ("built <time> for LCD-1.54"), and firmware from 0.9.8 on that does not is the 2.16's; anything
// older could be either. An install looks at the device's parts instead (find-device.js), and asks (chooseDevice) when they do not tell.
import { compareFirmware } from "./board.js";

export const DEVICES = {
  amoled216: {
    name: "2.16-inch AMOLED",
    bootKey: "A",   // the key that is the chip's BOOT button
    folder: "",   // (in the release's folder itself, where pages from before the 1.54 look too)
    images: [["bootloader", 0x0], ["partitions", 0x8000], ["tama", 0x10000], ["meets", 0x610000], ["pix", 0xB10000]],
  },
  lcd154: {
    name: "1.54-inch LCD",
    bootKey: "C",
    folder: "lcd154/",
    images: [["bootloader", 0x0], ["partitions", 0x8000], ["tama", 0x10000], ["meets", 0x610000], ["pix", 0xB10000]],
  },
};
export const DEFAULT_DEVICE = "amoled216";
const FIRST_VERSION_THAT_TELLS = "0.9.8";

// The device a Board's firmware was built for; null: it does not say.
export function deviceOf(board) {
  if (!board || !board.version) return null;
  if (board.builtFor === "LCD-1.54") return "lcd154";
  if (board.builtFor) return null;   // one this page does not know
  return compareFirmware(board, { version: FIRST_VERSION_THAT_TELLS }) >= 0 ? "amoled216" : null;
}

// The window that asks. `known`: the one the firmware says it is, coloured. Resolves with a key of DEVICES, or null when closed.
export function chooseDevice(known = null) {
  const dialog = document.getElementById("device-dialog");
  return new Promise((resolve) => {
    let chosen = null;
    for (const button of dialog.querySelectorAll("[data-device]")) {
      button.classList.toggle("main", button.dataset.device === known);
      button.onclick = () => { chosen = button.dataset.device; dialog.close(); };
    }
    document.getElementById("device-close").onclick = () => dialog.close();
    dialog.addEventListener("close", () => resolve(chosen), { once: true });   // (also Escape)
    dialog.showModal();
  });
}
