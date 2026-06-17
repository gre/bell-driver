#include "mqtt.h"

#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>

#include "config.h"
#include "servo.h"
#include "wifi_conn.h"

#ifndef MQTT_HOST
#define MQTT_HOST ""
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef MQTT_USER
#define MQTT_USER ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD ""
#endif
#ifndef MQTT_CLIENT_ID
#define MQTT_CLIENT_ID "bell_driver_esp32"
#endif

namespace {

// All topics live under homeassistant/<component>/bell/<object>/... so HA's
// MQTT discovery picks them up automatically.
constexpr const char *kAvailability =
    "homeassistant/binary_sensor/bell/availability";
constexpr const char *kStatus = "homeassistant/binary_sensor/bell/state";

constexpr const char *kDiscoveryRing = "homeassistant/button/bell/ring/config";
constexpr const char *kCommandRing = "homeassistant/button/bell/ring/command";

constexpr const char *kDiscoveryCalibrate =
    "homeassistant/button/bell/calibrate/config";
constexpr const char *kCommandCalibrate =
    "homeassistant/button/bell/calibrate/command";

constexpr const char *kDiscoveryIntensity =
    "homeassistant/number/bell/intensity/config";
constexpr const char *kStateIntensity =
    "homeassistant/number/bell/intensity/state";
constexpr const char *kCommandIntensity =
    "homeassistant/number/bell/intensity/set";

constexpr const char *kDiscoveryCount = "homeassistant/number/bell/count/config";
constexpr const char *kStateCount = "homeassistant/number/bell/count/state";
constexpr const char *kCommandCount = "homeassistant/number/bell/count/set";

constexpr const char *kDiscoveryCenter =
    "homeassistant/number/bell/center/config";
constexpr const char *kStateCenter = "homeassistant/number/bell/center/state";
constexpr const char *kCommandCenter = "homeassistant/number/bell/center/set";

constexpr const char *kDiscoverySwingUp =
    "homeassistant/number/bell/swing_up/config";
constexpr const char *kStateSwingUp = "homeassistant/number/bell/swing_up/state";
constexpr const char *kCommandSwingUp = "homeassistant/number/bell/swing_up/set";

constexpr const char *kDiscoverySwingDown =
    "homeassistant/number/bell/swing_down/config";
constexpr const char *kStateSwingDown =
    "homeassistant/number/bell/swing_down/state";
constexpr const char *kCommandSwingDown =
    "homeassistant/number/bell/swing_down/set";

constexpr const char *kDiscoverySwingPause =
    "homeassistant/number/bell/swing_pause/config";
constexpr const char *kStateSwingPause =
    "homeassistant/number/bell/swing_pause/state";
constexpr const char *kCommandSwingPause =
    "homeassistant/number/bell/swing_pause/set";

constexpr const char *kDiscoveryContinuous =
    "homeassistant/switch/bell/continuous/config";
constexpr const char *kStateContinuous =
    "homeassistant/switch/bell/continuous/state";
constexpr const char *kCommandContinuous =
    "homeassistant/switch/bell/continuous/set";

constexpr const char *kDiscoveryContTimeout =
    "homeassistant/number/bell/cont_timeout/config";
constexpr const char *kStateContTimeout =
    "homeassistant/number/bell/cont_timeout/state";
constexpr const char *kCommandContTimeout =
    "homeassistant/number/bell/cont_timeout/set";

WiFiClient g_wifi;
PubSubClient g_mqtt(g_wifi);

PendingRing g_pending;
bool g_pendingValid = false;

uint32_t g_nextRetry = 0;
uint32_t g_retryDelayMs = 2000;

void addDeviceBlock(JsonDocument &doc) {
  auto dev = doc["device"].to<JsonObject>();
  auto ids = dev["identifiers"].to<JsonArray>();
  ids.add("bell");
  dev["name"] = "Bell";
  dev["manufacturer"] = "DIY";
  dev["model"] = "ESP32-C6";
}

void publishUInt(const char *topic, unsigned int v) {
  char buf[8];
  int n = snprintf(buf, sizeof(buf), "%u", v);
  g_mqtt.publish(topic, (const uint8_t *)buf, n, true);
}

void publishConfigState() {
  const auto &cfg = configGet();
  publishUInt(kStateIntensity, cfg.intensity);
  publishUInt(kStateCount, cfg.count);
  publishUInt(kStateCenter, cfg.center_deg);
  publishUInt(kStateSwingUp, cfg.swing_up_step_ms);
  publishUInt(kStateSwingDown, cfg.swing_down_step_ms);
  publishUInt(kStateSwingPause, cfg.swing_pause_ms);
  publishUInt(kStateContTimeout, cfg.continuous_timeout_min);
}

unsigned int parseUInt(const uint8_t *payload, unsigned int length,
                       unsigned int fallback) {
  char buf[8];
  unsigned int copy = length < sizeof(buf) - 1 ? length : sizeof(buf) - 1;
  memcpy(buf, payload, copy);
  buf[copy] = '\0';
  long v = atol(buf);
  if (v < 0) return fallback;
  if (v > 65535) return 65535;
  return (unsigned int)v;
}

void onMessage(char *topic, uint8_t *payload, unsigned int length) {
  Serial.printf("[mqtt] rx %s (%u B)\n", topic, length);

  if (strcmp(topic, kCommandRing) == 0) {
    const auto &cfg = configGet();
    uint8_t intensity = cfg.intensity;
    uint8_t count = cfg.count;

    // Body is optional. HA's button press sends "PRESS" by default which
    // isn't JSON — that's fine, we fall back to the saved slider values.
    if (length > 0 && payload[0] == '{') {
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, payload, length);
      if (!err) {
        intensity = doc["intensity"] | intensity;
        count = doc["count"] | count;
      } else {
        Serial.printf("[mqtt] payload parse error: %s\n", err.c_str());
      }
    }

    Serial.printf("[mqtt] cmd ring intensity=%u count=%u\n", intensity, count);
    g_pending = {count, intensity};
    g_pendingValid = true;
    return;
  }

  if (strcmp(topic, kCommandCalibrate) == 0) {
    Serial.println("[mqtt] calibrate pressed");
    servoEnterCalibration();
    return;
  }

  if (strcmp(topic, kCommandContinuous) == 0) {
    // HA sends "ON" / "OFF" (default payloads). The resulting state is
    // published by the transition detector in loop(), so it also covers the
    // auto-stop timeout — no publish here.
    bool on = (length == 2 && payload[0] == 'O' && payload[1] == 'N');
    servoSetContinuous(on);
    return;
  }

  if (strcmp(topic, kCommandContTimeout) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length,
                                   configGet().continuous_timeout_min);
    if (configSetContinuousTimeoutMin(v))
      publishUInt(kStateContTimeout, configGet().continuous_timeout_min);
    return;
  }

  if (strcmp(topic, kCommandIntensity) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length, configGet().intensity);
    if (configSetIntensity(v)) publishUInt(kStateIntensity, configGet().intensity);
    return;
  }
  if (strcmp(topic, kCommandCount) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length, configGet().count);
    if (configSetCount(v)) publishUInt(kStateCount, configGet().count);
    return;
  }
  if (strcmp(topic, kCommandCenter) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length, configGet().center_deg);
    if (configSetCenterDeg(v)) {
      publishUInt(kStateCenter, configGet().center_deg);
      servoApplyCenterIfDriving();
    }
    return;
  }
  if (strcmp(topic, kCommandSwingUp) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length, configGet().swing_up_step_ms);
    if (configSetSwingUpMs(v)) publishUInt(kStateSwingUp, configGet().swing_up_step_ms);
    return;
  }
  if (strcmp(topic, kCommandSwingDown) == 0) {
    uint8_t v = (uint8_t)parseUInt(payload, length, configGet().swing_down_step_ms);
    if (configSetSwingDownMs(v))
      publishUInt(kStateSwingDown, configGet().swing_down_step_ms);
    return;
  }
  if (strcmp(topic, kCommandSwingPause) == 0) {
    uint16_t v = (uint16_t)parseUInt(payload, length, configGet().swing_pause_ms);
    if (configSetSwingPauseMs(v))
      publishUInt(kStateSwingPause, configGet().swing_pause_ms);
    return;
  }

  Serial.printf("[mqtt] unhandled topic %s\n", topic);
}

void publishOneDiscovery(const char *topic, const JsonDocument &doc) {
  char buf[640];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  bool ok = g_mqtt.publish(topic, (const uint8_t *)buf, n, true);
  Serial.printf("[mqtt] discovery %s -> %s (%uB)\n", ok ? "published" : "FAILED",
                topic, (unsigned)n);
}

void publishButton(const char *topic, const char *cmd, const char *name,
                   const char *uniq, const char *icon) {
  JsonDocument doc;
  doc["name"] = name;
  doc["command_topic"] = cmd;
  doc["availability_topic"] = kAvailability;
  doc["unique_id"] = uniq;
  doc["icon"] = icon;
  addDeviceBlock(doc);
  publishOneDiscovery(topic, doc);
}

void publishNumber(const char *cfg_topic, const char *cmd, const char *state,
                   const char *name, const char *uniq, int min, int max,
                   const char *unit, const char *icon) {
  JsonDocument doc;
  doc["name"] = name;
  doc["command_topic"] = cmd;
  doc["state_topic"] = state;
  doc["availability_topic"] = kAvailability;
  doc["unique_id"] = uniq;
  doc["min"] = min;
  doc["max"] = max;
  doc["step"] = 1;
  doc["mode"] = "slider";
  doc["unit_of_measurement"] = unit;
  doc["icon"] = icon;
  doc["entity_category"] = "config";
  addDeviceBlock(doc);
  publishOneDiscovery(cfg_topic, doc);
}

void publishSwitch(const char *cfg_topic, const char *cmd, const char *state,
                   const char *name, const char *uniq, const char *icon) {
  JsonDocument doc;
  doc["name"] = name;
  doc["command_topic"] = cmd;
  doc["state_topic"] = state;
  doc["availability_topic"] = kAvailability;
  doc["unique_id"] = uniq;
  doc["icon"] = icon;
  addDeviceBlock(doc);
  publishOneDiscovery(cfg_topic, doc);
}

void publishDiscovery() {
  publishButton(kDiscoveryRing, kCommandRing, "Ring", "bell_ring",
                "mdi:bell-ring");
  publishButton(kDiscoveryCalibrate, kCommandCalibrate, "Calibrate",
                "bell_calibrate", "mdi:tune-vertical");

  publishSwitch(kDiscoveryContinuous, kCommandContinuous, kStateContinuous,
                "Continuous Ring", "bell_continuous", "mdi:bell-ring");

  publishNumber(kDiscoveryIntensity, kCommandIntensity, kStateIntensity,
                "Intensity", "bell_intensity", BELL_INTENSITY_MIN,
                BELL_INTENSITY_MAX, "deg", "mdi:angle-acute");
  publishNumber(kDiscoveryCount, kCommandCount, kStateCount, "Count",
                "bell_count", 1, 9, "strikes", "mdi:counter");
  publishNumber(kDiscoveryCenter, kCommandCenter, kStateCenter, "Center",
                "bell_center", 60, 120, "deg", "mdi:angle-acute");
  publishNumber(kDiscoverySwingUp, kCommandSwingUp, kStateSwingUp,
                "Swing Up Step", "bell_swing_up", 0, 30, "ms",
                "mdi:arrow-up-bold");
  publishNumber(kDiscoverySwingDown, kCommandSwingDown, kStateSwingDown,
                "Swing Down Step", "bell_swing_down", 0, 10, "ms",
                "mdi:arrow-down-bold");
  publishNumber(kDiscoverySwingPause, kCommandSwingPause, kStateSwingPause,
                "Swing Pause", "bell_swing_pause", 0, 3000, "ms",
                "mdi:timer-sand");
  publishNumber(kDiscoveryContTimeout, kCommandContTimeout, kStateContTimeout,
                "Continuous Timeout", "bell_cont_timeout", 0, 60, "min",
                "mdi:timer-off");
}

bool tryConnect() {
  Serial.printf("[mqtt] connecting to %s:%d as '%s' ...\n", MQTT_HOST, MQTT_PORT,
                MQTT_CLIENT_ID);

  // LWT: broker auto-publishes "offline" if we drop without saying goodbye.
  bool ok = g_mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD,
                           kAvailability, 1, true, "offline");
  if (!ok) {
    Serial.printf("[mqtt] connect failed, state=%d\n", g_mqtt.state());
    return false;
  }

  Serial.println("[mqtt] connected");
  g_mqtt.publish(kAvailability, "online", true);
  g_mqtt.subscribe(kCommandRing, 1);
  g_mqtt.subscribe(kCommandCalibrate, 1);
  g_mqtt.subscribe(kCommandIntensity, 1);
  g_mqtt.subscribe(kCommandCount, 1);
  g_mqtt.subscribe(kCommandCenter, 1);
  g_mqtt.subscribe(kCommandSwingUp, 1);
  g_mqtt.subscribe(kCommandSwingDown, 1);
  g_mqtt.subscribe(kCommandSwingPause, 1);
  g_mqtt.subscribe(kCommandContinuous, 1);
  g_mqtt.subscribe(kCommandContTimeout, 1);
  // Purge the retained discovery config of the old "Strike Cycle" entity,
  // renamed to "Swing Pause" — otherwise HA keeps showing a dead slider.
  g_mqtt.publish("homeassistant/number/bell/cycle/config", "", true);
  publishDiscovery();
  publishConfigState();
  // Reflect the actual continuous-mode state (OFF after a reboot) so HA's
  // switch isn't left showing a stale ON from a retained command.
  g_mqtt.publish(kStateContinuous, servoIsContinuous() ? "ON" : "OFF", true);
  return true;
}

}  // namespace

void mqttBegin() {
  if (sizeof(MQTT_HOST) <= 1) {
    Serial.println("[mqtt] no broker configured (build_flags missing)");
    return;
  }

  // setBufferSize must precede connect — discovery payloads exceed the 256 B
  // default ([PubSubClient #764]).
  g_mqtt.setBufferSize(1024);
  g_mqtt.setKeepAlive(60);  // longer than the worst-case ring
  g_mqtt.setServer(MQTT_HOST, MQTT_PORT);
  g_mqtt.setCallback(onMessage);
}

void mqttTick() {
  if (!wifiIsConnected()) return;

  if (!g_mqtt.connected()) {
    uint32_t now = millis();
    if (now < g_nextRetry) return;
    if (tryConnect()) {
      g_retryDelayMs = 2000;
    } else {
      g_nextRetry = now + g_retryDelayMs;
      g_retryDelayMs = g_retryDelayMs < 60000 ? g_retryDelayMs * 2 : 60000;
    }
    return;
  }

  g_mqtt.loop();
}

bool mqttIsConnected() { return g_mqtt.connected(); }

bool mqttConsumePendingRing(PendingRing &out) {
  if (!g_pendingValid) return false;
  out = g_pending;
  g_pendingValid = false;
  return true;
}

void mqttPublishStatus(const char *state) {
  if (g_mqtt.connected()) g_mqtt.publish(kStatus, state, false);
}

void mqttPublishContinuous(bool on) {
  if (!g_mqtt.connected()) return;
  g_mqtt.publish(kStateContinuous, on ? "ON" : "OFF", true);
}
