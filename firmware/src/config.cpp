#include "config.h"

#include <Preferences.h>

#include "servo.h"

namespace {
RuntimeConfig g_config;
Preferences g_prefs;

// Bump this to reset all stored values to defaults on next boot.
constexpr uint16_t kSchemaVersion = 1;

constexpr uint8_t kCountMin = 1;
constexpr uint8_t kCountMax = 9;
constexpr uint8_t kCenterMin = 60;
constexpr uint8_t kCenterMax = 120;
constexpr uint8_t kSwingUpMin = 0;
constexpr uint8_t kSwingUpMax = 30;
constexpr uint8_t kSwingDownMin = 0;
constexpr uint8_t kSwingDownMax = 10;
constexpr uint16_t kSwingPauseMin = 0;     // 0 = back-to-back (continuous feel)
constexpr uint16_t kSwingPauseMax = 3000;
constexpr uint8_t kContTimeoutMin = 0;   // 0 = no auto-stop
constexpr uint8_t kContTimeoutMax = 60;

constexpr uint8_t kIntensityDefault = 25;
constexpr uint8_t kCountDefault = 1;
constexpr uint8_t kCenterDefault = 90;
constexpr uint8_t kSwingUpDefault = 20;   // slow wind-up (mid -> mid+amp)
constexpr uint8_t kSwingDownDefault = 0;  // snap-back rings the bell
constexpr uint16_t kSwingPauseDefault = 500;  // ms between strikes
constexpr uint8_t kContTimeoutDefault = 5;  // minutes
}  // namespace

void configBegin() {
  g_prefs.begin("bell", false);
  uint16_t v = g_prefs.getUShort("ver", 0);

  if (v != kSchemaVersion) {
    g_config.intensity = kIntensityDefault;
    g_config.count = kCountDefault;
    g_config.center_deg = kCenterDefault;
    g_config.swing_up_step_ms = kSwingUpDefault;
    g_config.swing_down_step_ms = kSwingDownDefault;
    g_config.swing_pause_ms = kSwingPauseDefault;
    g_config.continuous_timeout_min = kContTimeoutDefault;
    g_prefs.putUChar("int", g_config.intensity);
    g_prefs.putUChar("cnt", g_config.count);
    g_prefs.putUChar("ctr", g_config.center_deg);
    g_prefs.putUChar("sup", g_config.swing_up_step_ms);
    g_prefs.putUChar("sdn", g_config.swing_down_step_ms);
    g_prefs.putUShort("swp", g_config.swing_pause_ms);
    g_prefs.putUChar("cto", g_config.continuous_timeout_min);
    g_prefs.putUShort("ver", kSchemaVersion);
    Serial.printf(
        "[config] fresh NVS — int=%u count=%u ctr=%u swing=%u/%u pause=%u cont_to=%umin\n",
        g_config.intensity, g_config.count, g_config.center_deg,
        g_config.swing_up_step_ms, g_config.swing_down_step_ms,
        g_config.swing_pause_ms, g_config.continuous_timeout_min);
    return;
  }

  uint8_t i = g_prefs.getUChar("int", kIntensityDefault);
  uint8_t c = g_prefs.getUChar("cnt", kCountDefault);
  uint8_t ctr = g_prefs.getUChar("ctr", kCenterDefault);
  uint8_t sup = g_prefs.getUChar("sup", kSwingUpDefault);
  uint8_t sdn = g_prefs.getUChar("sdn", kSwingDownDefault);
  // "swp" and "cto" were added after the initial schema — a missing key
  // returns the default, so no schema bump (which would wipe tuned values) is
  // needed. The old "cyc" key, if present, is simply ignored.
  uint16_t swp = g_prefs.getUShort("swp", kSwingPauseDefault);
  uint8_t cto = g_prefs.getUChar("cto", kContTimeoutDefault);

  // Clamp on load — bounds may have shrunk since the value was saved. Re-write
  // only when clamping changed a value, to avoid a flash cycle every boot.
  uint8_t i0 = i, c0 = c, ctr0 = ctr, sup0 = sup, sdn0 = sdn, cto0 = cto;
  uint16_t swp0 = swp;
  if (i < BELL_INTENSITY_MIN) i = BELL_INTENSITY_MIN;
  if (i > BELL_INTENSITY_MAX) i = BELL_INTENSITY_MAX;
  if (c < kCountMin) c = kCountMin;
  if (c > kCountMax) c = kCountMax;
  if (ctr < kCenterMin) ctr = kCenterMin;
  if (ctr > kCenterMax) ctr = kCenterMax;
  if (sup > kSwingUpMax) sup = kSwingUpMax;
  if (sdn > kSwingDownMax) sdn = kSwingDownMax;
  if (swp > kSwingPauseMax) swp = kSwingPauseMax;
  if (cto > kContTimeoutMax) cto = kContTimeoutMax;

  g_config.intensity = i;
  g_config.count = c;
  g_config.center_deg = ctr;
  g_config.swing_up_step_ms = sup;
  g_config.swing_down_step_ms = sdn;
  g_config.swing_pause_ms = swp;
  g_config.continuous_timeout_min = cto;

  if (i != i0) g_prefs.putUChar("int", i);
  if (c != c0) g_prefs.putUChar("cnt", c);
  if (ctr != ctr0) g_prefs.putUChar("ctr", ctr);
  if (sup != sup0) g_prefs.putUChar("sup", sup);
  if (sdn != sdn0) g_prefs.putUChar("sdn", sdn);
  if (swp != swp0) g_prefs.putUShort("swp", swp);
  if (cto != cto0) g_prefs.putUChar("cto", cto);

  Serial.printf(
      "[config] loaded: int=%u count=%u ctr=%u swing=%u/%u pause=%u cont_to=%umin\n",
      g_config.intensity, g_config.count, g_config.center_deg,
      g_config.swing_up_step_ms, g_config.swing_down_step_ms,
      g_config.swing_pause_ms, g_config.continuous_timeout_min);
}

const RuntimeConfig &configGet() { return g_config; }

bool configSetIntensity(uint8_t v) {
  if (v < BELL_INTENSITY_MIN) v = BELL_INTENSITY_MIN;
  if (v > BELL_INTENSITY_MAX) v = BELL_INTENSITY_MAX;
  if (g_config.intensity == v) return false;
  g_config.intensity = v;
  g_prefs.putUChar("int", v);
  Serial.printf("[config] intensity = %u (saved)\n", v);
  return true;
}

bool configSetCount(uint8_t v) {
  if (v < kCountMin) v = kCountMin;
  if (v > kCountMax) v = kCountMax;
  if (g_config.count == v) return false;
  g_config.count = v;
  g_prefs.putUChar("cnt", v);
  Serial.printf("[config] count = %u (saved)\n", v);
  return true;
}

bool configSetCenterDeg(uint8_t v) {
  if (v < kCenterMin) v = kCenterMin;
  if (v > kCenterMax) v = kCenterMax;
  if (g_config.center_deg == v) return false;
  g_config.center_deg = v;
  g_prefs.putUChar("ctr", v);
  Serial.printf("[config] center = %u (saved)\n", v);
  return true;
}

bool configSetSwingUpMs(uint8_t v) {
  if (v > kSwingUpMax) v = kSwingUpMax;
  if (g_config.swing_up_step_ms == v) return false;
  g_config.swing_up_step_ms = v;
  g_prefs.putUChar("sup", v);
  Serial.printf("[config] swing_up_step = %u ms (saved)\n", v);
  return true;
}

bool configSetSwingDownMs(uint8_t v) {
  if (v > kSwingDownMax) v = kSwingDownMax;
  if (g_config.swing_down_step_ms == v) return false;
  g_config.swing_down_step_ms = v;
  g_prefs.putUChar("sdn", v);
  Serial.printf("[config] swing_down_step = %u ms (saved)\n", v);
  return true;
}

bool configSetSwingPauseMs(uint16_t v) {
  if (v < kSwingPauseMin) v = kSwingPauseMin;
  if (v > kSwingPauseMax) v = kSwingPauseMax;
  if (g_config.swing_pause_ms == v) return false;
  g_config.swing_pause_ms = v;
  g_prefs.putUShort("swp", v);
  Serial.printf("[config] swing pause = %u ms (saved)\n", v);
  return true;
}

bool configSetContinuousTimeoutMin(uint8_t v) {
  if (v > kContTimeoutMax) v = kContTimeoutMax;
  if (g_config.continuous_timeout_min == v) return false;
  g_config.continuous_timeout_min = v;
  g_prefs.putUChar("cto", v);
  Serial.printf("[config] continuous timeout = %u min (saved)\n", v);
  return true;
}
