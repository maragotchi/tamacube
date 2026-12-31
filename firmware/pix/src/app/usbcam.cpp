#include "usbcam.h"

#if PIX_USB_CAMERA

#include <SD.h>
#include <TamaBoard.h>
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <usb/usb_host.h>

#include "camera.h"
#include "hal/usb_serial_jtag_ll.h"
#include "pixflash.h"

// A camera on a splitter had its power before the board looks, so it answers within a second. A hub in the splitter is started first and
// then the camera behind it, which takes about another second.
constexpr uint32_t LOOK_MS = 4000, STOP_MS = 2000;
constexpr size_t MEMORY_NEEDED = 20 * 1024;  // the host's buffers and its description buffer (3 KB): internal RAM only
constexpr int MOST_DEVICES = 8;

struct Arrivals {
  uint8_t address[MOST_DEVICES];
  int count;
};

static void onEvent(const usb_host_client_event_msg_t *message, void *arg) {
  Arrivals *in = (Arrivals *)arg;
  if (message->event == USB_HOST_CLIENT_EVENT_NEW_DEV && in->count < MOST_DEVICES)
    in->address[in->count++] = message->new_dev.address;
}

// Its name, as far as it is plain letters (the descriptor holds two bytes a letter).
static void copyName(const usb_str_desc_t *from, char *to, size_t size) {
  size_t n = 0;
  for (int i = 0; from && i < (from->bLength - 2) / 2 && n + 1 < size; i++) {
    const uint16_t c = from->wData[i];
    if (c >= 32 && c < 127)
      to[n++] = (char)c;
  }
  while (n && to[n - 1] == ' ')
    n--;
  to[n] = 0;
}

static void writeDescription(const UsbCamInfo &info, const uint8_t *d, size_t bytes) {
  pixFlashLock();
  SD.mkdir(CAMERA_FOLDER);
  File f = SD.open(String(CAMERA_FOLDER) + "/usb_camera.txt", "w");
  if (f) {
    f.printf("%04x:%04x %s\n", info.vid, info.pid, info.name);
    for (size_t i = 0; i < bytes; i++)
      f.printf("%02x%c", d[i], i % 16 == 15 || i + 1 == bytes ? '\n' : ' ');
    f.close();
  }
  pixFlashUnlock();
}

static UsbCamResult ask(usb_host_client_handle_t client, uint8_t address, UsbCamInfo *info, uint8_t *copy, size_t copySize, size_t *copied) {
  usb_device_handle_t device;
  if (usb_host_device_open(client, address, &device) != ESP_OK)
    return USBCAM_NOTHING;
  UsbCamInfo found = {};
  const usb_device_desc_t *what = nullptr;
  const usb_config_desc_t *config = nullptr;
  usb_device_info_t about = {};
  if (usb_host_get_device_descriptor(device, &what) == ESP_OK && what) {
    found.vid = what->idVendor;
    found.pid = what->idProduct;
  }
  if (usb_host_device_info(device, &about) == ESP_OK)
    copyName(about.str_desc_product, found.name, sizeof found.name);
  UsbCamResult result = USBCAM_NOT_A_CAMERA;
  if (usb_host_get_active_config_descriptor(device, &config) == ESP_OK && config &&
      usbCamParse((const uint8_t *)config, config->wTotalLength, &found.desc) && found.desc.camera) {
    result = USBCAM_FOUND;
    *copied = min<size_t>(config->wTotalLength, copySize);
    memcpy(copy, config, *copied);
  }
  usb_host_device_close(client, device);
  *info = found;
  return result;
}

// The chip's one USB port back on the serial / JTAG side, as after the USB drive (firmware/tama/src/app/usbdrive.cpp) and at every start.
static void portBack() {
  usb_serial_jtag_ll_phy_enable_external(false);
}

// Everything let go of, in the order the library wants it. False: it is still busy after STOP_MS.
static bool stopHost(usb_host_client_handle_t client) {
  uint32_t flags;
  if (client) {
    usb_host_client_handle_events(client, 0);
    usb_host_client_deregister(client);
  }
  usb_host_device_free_all();
  const uint32_t t0 = millis();
  do {
    usb_host_lib_handle_events(pdMS_TO_TICKS(10), &flags);
    usb_host_lib_info_t left = {};
    if (usb_host_lib_info(&left) == ESP_OK && !left.num_devices && !left.num_clients && usb_host_uninstall() == ESP_OK)
      return true;
  } while (millis() - t0 < STOP_MS);
  return false;
}

UsbCamResult usbCamLook(UsbCamInfo *info) {
  static bool stuck = false;  // an earlier look could not stop the host: it cannot be started again
  memset(info, 0, sizeof *info);
  if (stuck)
    return USBCAM_FAILED;
  if (!pmuReadBattery().vbus)
    return USBCAM_NO_POWER;
  if (Serial.isPlugged())
    return USBCAM_COMPUTER;
  constexpr size_t COPY = 3000;
  uint8_t *copy = (uint8_t *)heap_caps_malloc(COPY, MALLOC_CAP_SPIRAM);
  size_t copied = 0;
  if (!copy || heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) < MEMORY_NEEDED) {
    free(copy);
    Serial.println("[pix] USB camera: not enough internal memory to look");
    return USBCAM_FAILED;
  }
  const uint32_t t0 = millis();
  UsbCamResult result = USBCAM_FAILED;
  usb_host_config_t config = {};
  config.intr_flags = ESP_INTR_FLAG_LEVEL1;
  esp_err_t error = usb_host_install(&config);
  if (error == ESP_OK) {
    Arrivals arrivals = {};
    usb_host_client_config_t clientConfig = {};
    clientConfig.max_num_event_msg = MOST_DEVICES;
    clientConfig.async.client_event_callback = onEvent;
    clientConfig.async.callback_arg = &arrivals;
    usb_host_client_handle_t client = nullptr;
    error = usb_host_client_register(&clientConfig, &client);
    if (error == ESP_OK)
      result = USBCAM_NOTHING;
    for (int asked = 0; error == ESP_OK && result != USBCAM_FOUND && millis() - t0 < LOOK_MS;) {
      uint32_t flags;
      usb_host_lib_handle_events(pdMS_TO_TICKS(10), &flags);
      usb_host_client_handle_events(client, 0);
      for (; asked < arrivals.count && result != USBCAM_FOUND; asked++) {
        const UsbCamResult one = ask(client, arrivals.address[asked], info, copy, COPY, &copied);
        if (one > result)  // (they stand in this order: nothing, not a camera, found)
          result = one;
      }
    }
    if (!stopHost(client)) {
      stuck = true;
      if (result != USBCAM_FOUND)
        result = USBCAM_FAILED;
    }
  }
  portBack();
  if (result == USBCAM_FOUND)
    writeDescription(*info, copy, copied);
  free(copy);
  Serial.printf("[pix] USB camera: result %d (%s), %04x:%04x \"%s\", %d x %d format %d, packets of %d, %u ms%s\n", result, esp_err_to_name(error), info->vid, info->pid, info->name,
                info->desc.width, info->desc.height, info->desc.format, info->desc.packet, (unsigned)(millis() - t0), stuck ? "; the host did not stop" : "");
  return result;
}

void usbCamText(UsbCamResult result, const UsbCamInfo &info, char line[40], char second[40]) {
  line[0] = second[0] = 0;
  switch (result) {
    case USBCAM_NO_POWER:
      strlcpy(line, "No power on the USB-C socket.", 40);
      strlcpy(second, "A camera needs a powered splitter.", 40);
      break;
    case USBCAM_COMPUTER:
      strlcpy(line, "Unplug the computer first.", 40);
      break;
    case USBCAM_NOTHING:
      strlcpy(line, "No camera found.", 40);
      break;
    case USBCAM_NOT_A_CAMERA:
      strlcpy(line, "This is not a camera:", 40);
      snprintf(second, 40, "%s", info.name[0] ? info.name : "a USB device without a name");
      break;
    case USBCAM_FOUND:
      snprintf(line, 40, "%s", info.name[0] ? info.name : "Camera found");
      if (info.desc.format == USB_VIDEO_NONE)
        strlcpy(second, "Its picture format is not supported.", 40);
      else
        snprintf(second, 40, "%d x %d, %s", info.desc.width, info.desc.height, info.desc.format == USB_VIDEO_YUY2 ? "YUY2" : "JPEG");
      break;
    case USBCAM_FAILED:
      strlcpy(line, "USB did not start.", 40);
      strlcpy(second, "Restart the device, then try again.", 40);
      break;
    default:
      break;
  }
}

#endif  // PIX_USB_CAMERA
