#pragma once

#include <Arduino.h>

struct RuntimeConfig {
  uint8_t intensity;          // strike amplitude in degrees, 5..50
  uint8_t count;              // strikes per ring, 1..9
  uint8_t center_deg;         // neutral position, 60..120 (mechanical trim)
  uint8_t swing_up_step_ms;   // wind-up speed, 0..30 (ms per degree)
  uint8_t swing_down_step_ms; // release speed, 0..10 (0 = snap = ring)
  uint16_t swing_pause_ms;    // strict pause between swings/strikes, 0..3000 (0 = back-to-back)
  uint8_t continuous_timeout_min;  // auto-stop continuous mode after N min, 0..60 (0 = no limit)
};

void configBegin();

const RuntimeConfig &configGet();

// Setters clamp, persist to NVS, and return true if the value changed.
bool configSetIntensity(uint8_t v);
bool configSetCount(uint8_t v);
bool configSetCenterDeg(uint8_t v);
bool configSetSwingUpMs(uint8_t v);
bool configSetSwingDownMs(uint8_t v);
bool configSetSwingPauseMs(uint16_t v);
bool configSetContinuousTimeoutMin(uint8_t v);
