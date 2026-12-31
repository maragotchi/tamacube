// Is there a camera on the USB-C socket? Looked for when the menu's row "USB camera" is pressed, never by itself. For a later version, in
// which such a camera would take the place of the pictures in /pix_camera: so far it only says what it found, and the row exists
// only in a build with PIX_USB_CAMERA 1 (tools/pix/README.md, "A camera on the USB-C socket").
// The board cannot power a camera: its socket only takes power in. It needs a USB-C splitter with a supply of its own.
#pragma once
#include <Arduino.h>

#include "usbcam_desc.h"

#ifndef PIX_USB_CAMERA
#define PIX_USB_CAMERA 0
#endif

enum UsbCamResult : uint8_t {
  USBCAM_NOT_LOOKED,
  USBCAM_NO_POWER,      // no 5 V on the socket, so nothing on it can run
  USBCAM_COMPUTER,      // a computer is on the cable: the port stays its serial port
  USBCAM_NOTHING,       // nothing answered
  USBCAM_NOT_A_CAMERA,  // something did (its name is there), without a video stream
  USBCAM_FOUND,
  USBCAM_FAILED,        // the USB host did not start or did not stop: only a restart gives a second try
};

struct UsbCamInfo {
  uint16_t vid, pid;
  char name[32];  // what it calls itself, "" for nothing
  UsbCameraDesc desc;
};

// Looks for at most four seconds, on the loop task, with the toy paused. The serial port is away meanwhile and back afterwards. A camera's
// description also goes to /pix_camera/usb_camera.txt, for whoever writes the next part.
UsbCamResult usbCamLook(UsbCamInfo *info);
void usbCamText(UsbCamResult result, const UsbCamInfo &info, char line[40], char second[40]);  // for the menu's help lines
