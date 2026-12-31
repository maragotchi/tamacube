#include "board_touch.h"

#include <Preferences.h>
#include <TouchDrvCSTXXX.hpp>
#include <Wire.h>

#include "TamaBoard.h"

#ifdef TAMA_BOARD_DEVKIT  // no touch chip: placeholders so the driver still compiles (touchBegin never starts it)
#define TP_RST -1
#define TP_INT -1
#define IIC_SDA -1
#define IIC_SCL -1
#endif

#ifdef TAMA_BOARD_LCD154
// The 1.54's touch chip, a CST816: one finger, in the LCD's own pixels (0..239). Read here and not through SensorLib's driver for it:
// left alone for a few seconds the chip stops answering, and that driver then waits a whole second for every read (Stream's timeout),
// with the game standing still. Here an unanswered read is "no finger", at once.
class Cst816 {
 public:
  bool begin() {
    pinMode(TP_INT, INPUT_PULLUP);
    wakeup();
    delay(60);  // it answers about 50 ms after a reset
    uint8_t id;
    if (!read(0xA7, &id, 1))
      return false;
    Serial.printf("[touch] CST816, chip id %02x\n", id);
    stayAwake();
    return true;
  }
  uint8_t getPoint(int16_t *x, int16_t *y, uint8_t) {
    if (!staysAwake)
      stayAwake();
    uint8_t r[5];  // 0x02: fingers, then x and y, high byte first (the high bytes' upper half holds other things)
    if (!read(0x02, r, sizeof r) || r[0] == 0 || r[0] == 0xFF)
      return 0;
    x[0] = (int16_t)((r[1] & 0x0F) << 8 | r[2]);
    y[0] = (int16_t)((r[3] & 0x0F) << 8 | r[4]);
    return 1;
  }
  void sleep() {
    write(0xE5, 0x03);
  }
  void wakeup() {
    pinMode(TP_RST, OUTPUT);
    digitalWrite(TP_RST, LOW);
    delay(10);
    digitalWrite(TP_RST, HIGH);
    staysAwake = false;
  }

 private:
  static constexpr uint8_t ADDRESS = 0x15;
  bool staysAwake = false;  // since its last reset it has been told not to doze off by itself: touchSleep decides that
  void stayAwake() {
    staysAwake = write(0xFE, 0x01);
  }
  static bool read(uint8_t reg, uint8_t *out, uint8_t count) {
    Wire.beginTransmission(ADDRESS);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(ADDRESS, count) != count)
      return false;
    for (uint8_t i = 0; i < count; i++)
      out[i] = Wire.read();
    return true;
  }
  static bool write(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(ADDRESS);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
  }
};
static Cst816 chip;
#else
static TouchDrvCST92xx chip;
#endif
static bool online = false;
static float affine[6];
static bool calibrated = false;  // it is the stored one, not the factory's

// Raw chip coordinates -> screen coordinates for the default screen direction: both axes run backwards. Read from a calibrated board
// (serial K); the four-cross calibration refines it for each board.
#ifdef TAMA_BOARD_LCD154
// The chip counts from the LCD's corner in rotation 0 (Waveshare's examples); the default way up here is rotation 2, and the app's
// drawing surface has two pixels for each of the LCD's.
static const float FACTORY_AFFINE[6] = {-2, 0, 478, 0, -2, 478};
#else
static const float FACTORY_AFFINE[6] = {-0.894f, -0.016f, 451.9f, 0.021f, -0.987f, 469.9f};
#endif

constexpr const char *NVS_NAMESPACE = "tama";
constexpr const char *NVS_KEY = "touchaff";

static void IRAM_ATTR onTouchInterrupt() {}  // the chip is polled; the pin only has to be a configured input

bool touchBegin() {
#ifdef TAMA_BOARD_DEVKIT
  Serial.println("[touch] this board has no touch screen");
  return false;  // stays offline: every other function here then does nothing
#endif
#ifdef TAMA_BOARD_LCD154
  if (!chip.begin()) {
    Serial.println("[touch] not online");
    return false;
  }
#else
  chip.setPins(TP_RST, TP_INT);
  if (!chip.begin(Wire, CST92XX_SLAVE_ADDRESS, IIC_SDA, IIC_SCL)) {
    Serial.println("[touch] not online");
    return false;
  }
  Serial.print("[touch] ");
  Serial.println(chip.getModelName());
  chip.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
  chip.setSwapXY(true);
  chip.setMirrorXY(true, false);
  attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchInterrupt, FALLING);
#endif

  Preferences nvs;
  const bool haveCalibration =
      nvs.begin(NVS_NAMESPACE, true) && nvs.getBytes(NVS_KEY, affine, sizeof affine) == sizeof affine;
  nvs.end();
  if (!haveCalibration)
    memcpy(affine, FACTORY_AFFINE, sizeof affine);
  calibrated = haveCalibration;
  online = true;
  if (!haveCalibration && boardRotationFlipped())
    touchTurn();
  return true;
}

void touchTurn() {
  if (!online)
    return;
  for (float &v : affine)
    v = -v;
  affine[2] += LCD_WIDTH - 1;
  affine[5] += LCD_HEIGHT - 1;
  if (calibrated)
    touchSaveCalibration(affine);
}

bool touchAvailable() {
  return online;
}

// The chip's driver writes every finger it sees into the arrays it is given, however many were asked for (two at most on this chip):
// the arrays are always long enough for that (with room for one, a second finger used to be written past their end).
constexpr int MAX_FINGERS = 8;

bool touchReadRaw(int *rx, int *ry) {
  if (!online)
    return false;
  int16_t x[MAX_FINGERS], y[MAX_FINGERS];
  if (!chip.getPoint(x, y, 1))
    return false;
  *rx = x[0];
  *ry = y[0];
  return true;
}

int touchReadAll(int *xs, int *ys, int max) {
  if (!online || max <= 0)
    return 0;
  int16_t x[MAX_FINGERS], y[MAX_FINGERS];
  int n = chip.getPoint(x, y, (uint8_t)min(max, MAX_FINGERS));
  if (n > max)
    n = max;
  for (int i = 0; i < n; i++) {
    const float gx = affine[0] * x[i] + affine[1] * y[i] + affine[2];
    const float gy = affine[3] * x[i] + affine[4] * y[i] + affine[5];
    xs[i] = constrain((int)lroundf(gx), 0, LCD_WIDTH - 1);
    ys[i] = constrain((int)lroundf(gy), 0, LCD_HEIGHT - 1);
  }
  return n;
}

bool touchRead(int *x, int *y) {
  int rx, ry;
  if (!touchReadRaw(&rx, &ry))
    return false;
  const float gx = affine[0] * rx + affine[1] * ry + affine[2];
  const float gy = affine[3] * rx + affine[4] * ry + affine[5];
  *x = constrain((int)lroundf(gx), 0, LCD_WIDTH - 1);
  *y = constrain((int)lroundf(gy), 0, LCD_HEIGHT - 1);
  return true;
}

bool touchTapEvent(int *x, int *y) {
  static bool wasDown = false;
  int tx, ty;
  const bool down = touchRead(&tx, &ty);
  const bool event = down && !wasDown;
  if (event) {
    *x = tx;
    *y = ty;
  }
  wasDown = down;
  return event;
}

static bool asleep = false;  // touchSleep had the last word (the chip scans from power-on until then)

void touchSleep() {
  if (online) {
    chip.sleep();
    asleep = true;
  }
}

void touchWake() {
  if (!online)
    return;
  chip.wakeup();  // a reset pulse: the chip needs about 150 ms before it answers
  pinMode(TP_INT, INPUT_PULLUP);
  asleep = false;
}

bool touchScanning() {
  return online && !asleep;
}

void touchGetCalibration(float a[6]) {
  memcpy(a, affine, sizeof affine);
}
void touchUseCalibration(const float a[6]) {
  memcpy(affine, a, sizeof affine);
}

void touchSaveCalibration(const float a[6]) {
  touchUseCalibration(a);
  calibrated = true;
  Preferences nvs;
  if (nvs.begin(NVS_NAMESPACE, false))
    nvs.putBytes(NVS_KEY, affine, sizeof affine);
  nvs.end();
}

void touchForgetCalibration() {
  Preferences nvs;
  if (nvs.begin(NVS_NAMESPACE, false))
    nvs.remove(NVS_KEY);
  nvs.end();
  memcpy(affine, FACTORY_AFFINE, sizeof affine);
  calibrated = false;
  if (boardRotationFlipped())
    touchTurn();
}

// Least squares fit of v = a*rx + b*ry + c over the four points (solved by Cramer's rule). False when the points are degenerate.
static bool fitPlane(const int raw[4][2], const int screen[4][2], int axis, float *out) {
  double S[3][3] = {}, B[3] = {};
  for (int i = 0; i < 4; i++) {
    const double r[3] = {(double)raw[i][0], (double)raw[i][1], 1};
    for (int a = 0; a < 3; a++) {
      B[a] += r[a] * screen[i][axis];
      for (int b = 0; b < 3; b++)
        S[a][b] += r[a] * r[b];
    }
  }
  auto det3 = [](double m[3][3]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  };
  const double D = det3(S);
  if (fabs(D) < 1e-9)
    return false;
  for (int k = 0; k < 3; k++) {
    double M[3][3];
    memcpy(M, S, sizeof M);
    for (int a = 0; a < 3; a++)
      M[a][k] = B[a];
    out[k] = det3(M) / D;
  }
  return true;
}

bool touchFitCalibration(const int raw[4][2], const int screen[4][2], float a[6], float *worst) {
  if (!fitPlane(raw, screen, 0, a) || !fitPlane(raw, screen, 1, a + 3))
    return false;
  *worst = 0;
  for (int i = 0; i < 4; i++) {
    const float x = raw[i][0], y = raw[i][1], ex = a[0] * x + a[1] * y + a[2] - screen[i][0], ey = a[3] * x + a[4] * y + a[5] - screen[i][1];
    *worst = max(*worst, sqrtf(ex * ex + ey * ey));
  }
  return true;
}

void touchPrintCalibration() {
  Serial.printf("[touch] affine %.5f %.5f %.3f  %.5f %.5f %.3f\n", affine[0], affine[1], affine[2], affine[3],
                affine[4], affine[5]);
#ifdef TAMA_BOARD_LCD154
  int rx, ry, x, y;
  if (touchReadRaw(&rx, &ry) && touchRead(&x, &y))
    Serial.printf("[touch] finger at raw %d,%d -> screen %d,%d\n", rx, ry, x, y);
  else
    Serial.printf("[touch] no finger (chip %s)\n", !online ? "not found" : touchScanning() ? "awake" : "asleep");
#endif
}
