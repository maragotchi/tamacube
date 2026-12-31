// What a USB device says about itself, read as a camera: is there a video stream, and which picture would suit the toy best. Only the
// bytes of its configuration descriptor (USB Video Class 1.5, chapter 3), checked against their lengths, and no Arduino, so that
// tools/pix/t_usbcam.py runs it on the PC over the descriptors of real cameras.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum UsbVideoFormat : uint8_t { USB_VIDEO_NONE, USB_VIDEO_YUY2, USB_VIDEO_MJPEG, USB_VIDEO_OTHER };

struct UsbCameraDesc {
  bool camera;             // it has a video streaming interface
  uint8_t streamInterface;  // that interface's number
  UsbVideoFormat format;   // the picture that suits the toy best: its format, its numbers and its size (NONE: only formats we cannot read)
  uint8_t formatIndex, frameIndex;
  uint16_t width, height;
  uint8_t sizes;           // how many picture sizes it has, in all its formats
  uint16_t packet;         // the most bytes one packet of its video endpoint carries at this speed
  uint8_t endpoint;        // that endpoint's address
  bool bulk;               // it sends its video in bulk, not in a fixed time slot
};

// How well a picture suits, smaller is better. The toy's camera sends 320 x 240 in Y Cb Y Cr, which is YUY2 byte for byte: that one first,
// then JPEG of that size, then the smallest of the larger ones, then the largest of the smaller ones.
inline uint32_t usbCamRank(UsbVideoFormat format, uint32_t w, uint32_t h) {
  const bool exact = w == 320 && h == 240, covers = w >= 320 && h >= 240;
  const uint32_t pixels = w * h > 0x0fffffff ? 0x0fffffff : w * h;
  const uint32_t rank = exact ? 0 : covers ? pixels : 0x20000000 - pixels;
  return rank * 2 + (exact ? format != USB_VIDEO_YUY2 : format != USB_VIDEO_MJPEG);  // a larger raw picture takes this slow USB too long
}

// False: not a configuration descriptor. True: read, and `out` says whether it is a camera.
inline bool usbCamParse(const uint8_t *d, size_t bytes, UsbCameraDesc *out) {
  memset(out, 0, sizeof *out);
  if (bytes < 9 || d[0] < 9 || d[1] != 0x02)
    return false;
  const size_t total = d[2] | d[3] << 8;
  if (total < bytes)
    bytes = total;
  uint32_t best = 0xffffffff;
  bool video = false;  // inside a video streaming interface
  UsbVideoFormat format = USB_VIDEO_NONE;
  uint8_t formatIndex = 0;
  for (size_t at = 0; at + 2 <= bytes;) {
    const uint8_t *p = d + at;
    const uint8_t length = p[0], type = p[1];
    if (length < 2 || at + length > bytes)
      break;  // it says more than there is: what came before still counts
    at += length;
    if (type == 0x04 && length >= 9) {  // an interface: class 0x0E is video, subclass 2 its stream
      video = p[5] == 0x0e && p[6] == 0x02;
      if (video && !out->camera) {
        out->camera = true;
        out->streamInterface = p[2];
      } else if (video && p[2] != out->streamInterface) {
        video = false;  // a second stream (a camera with two eyes): the first is the one we take
      }
      if (video && p[3] == 0)
        format = USB_VIDEO_NONE;
    } else if (type == 0x05 && length >= 7 && video && (p[2] & 0x80)) {  // the endpoint of one of its settings
      const uint8_t kind = p[3] & 3;
      const uint16_t packet = (uint16_t)(((p[4] | p[5] << 8) & 0x7ff) * (1 + ((p[5] >> 3) & 3)));
      if ((kind == 1 || kind == 2) && packet >= out->packet) {
        out->packet = packet;
        out->endpoint = p[2];
        out->bulk = kind == 2;
      }
    } else if (type == 0x24 && length >= 4 && video) {  // the stream's own lines
      const uint8_t what = p[2];
      if (what == 0x04 && length >= 21) {  // raw pictures, named by a GUID that begins with the format's four letters
        format = !memcmp(p + 5, "YUY2", 4) ? USB_VIDEO_YUY2 : USB_VIDEO_OTHER;
        formatIndex = p[3];
      } else if (what == 0x06) {
        format = USB_VIDEO_MJPEG;
        formatIndex = p[3];
      } else if (what == 0x10 || what == 0x0a || what == 0x0c || what == 0x12 || what == 0x13) {  // H.264 and the like
        format = USB_VIDEO_OTHER;
        formatIndex = p[3];
      } else if ((what == 0x05 || what == 0x07 || what == 0x11) && length >= 9 && format != USB_VIDEO_NONE) {  // one picture size
        const uint16_t w = (uint16_t)(p[5] | p[6] << 8), h = (uint16_t)(p[7] | p[8] << 8);
        if (out->sizes < 255)
          out->sizes++;
        const uint32_t rank = usbCamRank(format, w, h);
        if (format != USB_VIDEO_OTHER && w && h && rank < best) {
          best = rank;
          out->format = format;
          out->formatIndex = formatIndex;
          out->frameIndex = p[3];
          out->width = w;
          out->height = h;
        }
      }
    }
  }
  return true;
}
