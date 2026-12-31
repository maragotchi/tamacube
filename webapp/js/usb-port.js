// How a page here reaches the device: the browser's own window that asks for a USB port, and which browsers have one.
//
// A browser without Web Serial (Safari, a Firefox before 151, most phones) cannot reach the device at all: the page says so at once, in a banner at its
// top, and nothing in its parts can be pressed: the buttons are grey (the owner, 2 December). ?noserial shows the page as such a browser
// sees it.
// Chrome on Android has Web Serial (since 148) but finds Bluetooth ports only, no USB ones, so its connect window is always empty (the owner
// tried a phone, 3 December). There the page reaches the device through WebUSB instead: Google's web-serial-polyfill opens the chip's own USB
// port (a plain USB serial device, CDC-ACM) and hands back an object that works like a Web Serial port. An Android browser without WebUSB
// (Firefox) cannot connect at all.
import { serial as usbSerial } from "../vendor/web-serial-polyfill.js";

const params = new URLSearchParams(location.search);
export const NO_SERIAL = "This browser cannot connect to the device. Use Chrome or Edge on a computer, or Chrome on Android.";
// Chrome's "Desktop site" (the default on Android tablets) calls itself Linux instead: a Linux browser, not a Chromebook, whose only pointer
// is a touch screen is taken for Android too.
const ua = navigator.userAgent;
const android = /Android/i.test(ua) || navigator.userAgentData?.platform === "Android"
  || (/Linux/.test(ua) && !/CrOS/.test(ua) && navigator.maxTouchPoints > 0 && matchMedia("(pointer: coarse)").matches);
export const viaUsb = android && "usb" in navigator;
const serialApi = viaUsb ? usbSerial : !android && "serial" in navigator ? navigator.serial : null;
export const noSerial = params.has("noserial") || (!serialApi && !params.has("fake"));

const ESPRESSIF = 0x303a;   // the board's own USB port

export function pickPort() {
  return serialApi.requestPort({ filters: [{ usbVendorId: ESPRESSIF }] });
}

// The device this page has already been allowed to use, when it is plugged in and the only one: no question is asked then. Else null.
export async function knownPort() {
  const ports = (await serialApi.getPorts()).filter((p) => p.getInfo().usbVendorId === ESPRESSIF);
  return ports.length === 1 ? ports[0] : null;
}

// The port again after the board restarted (an install ends so). A Web Serial port lives on; a WebUSB device comes back as a new one, which
// the browser hands out without asking again, as the page already had leave to use it.
export async function portAgain(port) {
  if (!viaUsb) return port;
  for (let tries = 0; tries < 10; tries++) {
    const ports = await usbSerial.getPorts();
    const back = ports.find((p) => p.getInfo().usbVendorId === ESPRESSIF);
    if (back) return back;
    await new Promise((resolve) => setTimeout(resolve, 500));
  }
  return port;
}
