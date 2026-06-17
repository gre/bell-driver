#include <Arduino.h>

#include "config.h"
#include "servo.h"

#if ENABLE_NETWORKING
#include "mqtt.h"
#include "wifi_conn.h"
#endif

namespace {

String serialBuf;

void printHelp() {
  Serial.println(F("=== bell-driver — serial commands ==="));
  Serial.println(F("  r                 ring (saved intensity / count)"));
  Serial.println(F("  r <int> [count]   ring, e.g. 'r 30 3' = 30deg, 3 strikes"));
  Serial.println(F("  s                 sweep servo 60->120->90 (no strike)"));
  Serial.println(F("  c                 calibration — hold center 10s"));
  Serial.println(F("  m 1 / m 0         continuous ring mode on / off"));
  Serial.println(F("  t <min>           continuous auto-stop timeout (0=off)"));
  Serial.println(F("  x                 relax servo now (stop PWM)"));
  Serial.println(F("  ?                 print this help"));
  Serial.println(F("====================================="));
}

void doRing(uint8_t count, uint8_t intensity) {
  if (servoIsBusy()) {
    Serial.println("[ring] ignored — already ringing");
    return;
  }
  ringBell(count, intensity);  // non-blocking; status handled by loop detector
}

void handleSerialLine(String line) {
  line.trim();
  if (line.length() == 0) return;
  Serial.printf("[serial] got: '%s'\n", line.c_str());

  if (line == "?") { printHelp(); return; }
  if (line == "s") { servoSweep(); return; }
  if (line == "c") { servoEnterCalibration(); return; }
  if (line == "x") { servoRelaxNow(); return; }
  if (line.startsWith("m")) { servoSetContinuous(line.indexOf('0') < 0); return; }
  if (line.startsWith("t")) {
    configSetContinuousTimeoutMin((uint8_t)line.substring(1).toInt());
    return;
  }

  if (line[0] == 'r') {
    const auto &cfg = configGet();
    int intensity = cfg.intensity;
    int count = cfg.count;
    // Optional "<int> [count]" after the 'r'.
    int values[2] = {-1, -1};
    int slot = 0, idx = 1;
    while (idx <= (int)line.length() && slot < 2) {
      int next = line.indexOf(' ', idx);
      String tok = (next < 0) ? line.substring(idx) : line.substring(idx, next);
      tok.trim();
      if (tok.length() > 0) values[slot++] = tok.toInt();
      if (next < 0) break;
      idx = next + 1;
    }
    if (values[0] >= 0) intensity = values[0];
    if (values[1] >= 0) count = values[1];
    doRing((uint8_t)count, (uint8_t)intensity);
    return;
  }

  Serial.printf("[err] unknown command '%s' (try '?')\n", line.c_str());
}

void readSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    // Treat both \r and \n as line terminators (miniterm sends \r on Enter).
    if (c == '\r' || c == '\n') {
      if (serialBuf.length() > 0) {
        handleSerialLine(serialBuf);
        serialBuf = "";
      }
    } else if (serialBuf.length() < 64) {
      serialBuf += c;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);

  // Give the USB host a moment to enumerate so the boot banner isn't swallowed.
  // Cap the wait so a missing host doesn't block boot.
  uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) delay(50);
  delay(300);

  Serial.println();
  Serial.println(F("============================================="));
  Serial.println(F(" bell-driver firmware (ESP32-C6)"));
  Serial.printf(" SDK: %s\n", ESP.getSdkVersion());
  Serial.printf(" Networking: %s\n",
                ENABLE_NETWORKING ? "ENABLED" : "DISABLED (servo only)");
  // Log the reset cause — ESP_RST_BROWNOUT/POWERON here points at a servo
  // power-delivery problem (see README), not a firmware fault.
  Serial.printf(" Reset reason: %d\n", (int)esp_reset_reason());
  Serial.println(F("============================================="));

  servoInit();  // leaves the servo relaxed (no motion at boot)
  configBegin();

#if ENABLE_NETWORKING
  wifiBegin();
  mqttBegin();
#endif

  printHelp();
}

void loop() {
  servoTick();
#if ENABLE_NETWORKING
  wifiTick();
  mqttTick();

  // Publish Continuous Ring switch state on any on/off transition — covers
  // HA/serial toggles and the auto-stop timeout, all through one path.
  static bool prevContinuous = false;
  bool cont = servoIsContinuous();
  if (cont != prevContinuous) {
    prevContinuous = cont;
    mqttPublishContinuous(cont);
  }

  // Publish ringing/idle status on any busy transition (finite ring OR
  // continuous), now that rings are non-blocking and finish in servoTick().
  static bool prevBusy = false;
  bool busy = servoIsBusy();
  if (busy != prevBusy) {
    prevBusy = busy;
    mqttPublishStatus(busy ? "ringing" : "idle");
  }

  PendingRing p;
  if (mqttConsumePendingRing(p)) {
    doRing(p.count, p.intensity);
  }
#endif
  readSerial();
}
