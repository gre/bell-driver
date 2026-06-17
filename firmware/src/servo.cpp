#include "servo.h"

#include "config.h"

namespace {

constexpr uint32_t kCalibrationHoldMs = 10000;

bool g_initialized = false;

// True while the LEDC channel is actively emitting pulses (servo holding a
// position). False once we've written duty 0 to let it relax.
bool g_driving = false;

// Timestamp at which the PWM will be stopped, or 0 if no relax is pending.
// Set when a ring finishes; cleared when a new ring starts inside the window,
// by servoTick() once the relax fires, or by servoRelaxNow().
uint32_t g_relax_at_ms = 0;

// --- Unified swing engine -------------------------------------------------
// Drives both finite rings (Ring, count N) and continuous (infinite count)
// from servoTick(), non-blocking. A "swing" = wind-up + snap = one strike;
// between strikes we wait the configurable Swing Pause (0 = back-to-back).
enum class Phase { Idle, WindUp, Release, Pause };
Phase g_phase = Phase::Idle;
int32_t g_remaining = 0;        // strikes left; < 0 = infinite (continuous)
bool g_continuous = false;      // true if this run is the Continuous switch
int32_t g_amp = 0;             // captured amplitude for finite rings
int32_t g_pos = 0;             // current commanded angle
uint32_t g_step_at_ms = 0;      // millis() at which the next step/phase runs
uint32_t g_cont_start_ms = 0;   // start time, for the continuous safety timeout

void setPulseUs(uint8_t pin, uint32_t us) {
  const uint32_t max_duty = (1u << SERVO_RESOLUTION_BITS) - 1;
  uint32_t duty = (us * (max_duty + 1u)) / SERVO_PERIOD_US;
  if (duty > max_duty) duty = max_duty;
  ledcWrite(pin, duty);
}

void setAngle(int32_t angle_deg) {
  if (angle_deg < 0) angle_deg = 0;
  if (angle_deg > 180) angle_deg = 180;
  uint32_t us = SERVO_MIN_US +
                ((SERVO_MAX_US - SERVO_MIN_US) * (uint32_t)angle_deg) / 180u;
  setPulseUs(PIN_BELL_PWM, us);
}

// Bring PWM up at center if it isn't already running, giving the arm time to
// physically reach center on a cold start. Cancels any pending relax.
void ensureDriving() {
  const auto &cfg = configGet();
  if (g_driving) {
    g_relax_at_ms = 0;
    setAngle(cfg.center_deg);
    return;
  }
  setAngle(cfg.center_deg);
  g_driving = true;
  g_relax_at_ms = 0;
  Serial.println("[servo] PWM on, holding center");
  delay(PWM_WARMUP_MS);
}

void scheduleRelax() { g_relax_at_ms = millis() + IDLE_RELAX_MS; }

// Start the swing engine. `remaining` < 0 means infinite (continuous).
void startSwinging(int32_t remaining, bool continuous) {
  ensureDriving();
  const auto &cfg = configGet();
  g_pos = cfg.center_deg;
  setAngle(g_pos);
  g_remaining = remaining;
  g_continuous = continuous;
  g_cont_start_ms = millis();
  g_phase = Phase::WindUp;
  g_step_at_ms = millis();
}

// Stop the engine. `recenter` snaps back to center first (for an interrupt);
// when a ring finished naturally it is already at center.
void stopSwinging(bool recenter) {
  g_phase = Phase::Idle;
  g_remaining = 0;
  g_continuous = false;
  if (recenter) setAngle(configGet().center_deg);
  scheduleRelax();
}

}  // namespace

void servoInit() {
  if (g_initialized) return;
  bool ok = ledcAttach(PIN_BELL_PWM, SERVO_FREQ_HZ, SERVO_RESOLUTION_BITS);
  // Start relaxed (duty 0) so the servo doesn't buzz at center on boot.
  ledcWrite(PIN_BELL_PWM, 0);
  g_driving = false;
  Serial.printf("[servo] init: PWM on GPIO%d ledc=%s\n", PIN_BELL_PWM,
                ok ? "ok" : "FAIL");
  g_initialized = true;
}

void servoTick() {
  if (g_phase != Phase::Idle) {
    uint32_t now = millis();

    // Continuous safety auto-stop after the configured timeout (0 = no limit).
    if (g_continuous) {
      const uint8_t to = configGet().continuous_timeout_min;
      if (to > 0 && (now - g_cont_start_ms) >= (uint32_t)to * 60000UL) {
        Serial.printf("[servo] continuous timeout (%u min) — auto-stop\n", to);
        stopSwinging(true);
        return;
      }
    }

    if ((int32_t)(now - g_step_at_ms) < 0) return;

    const auto &cfg = configGet();
    const int32_t center = cfg.center_deg;
    // Continuous reads amplitude live; a finite ring uses its captured value.
    const int32_t top = center + (g_continuous ? (int32_t)cfg.intensity : g_amp);

    switch (g_phase) {
      case Phase::WindUp: {
        const uint8_t step = cfg.swing_up_step_ms;
        if (step == 0) g_pos = top;
        else if (g_pos != top) g_pos += (top > g_pos) ? 1 : -1;
        setAngle(g_pos);
        g_step_at_ms = now + step;
        if (g_pos == top) g_phase = Phase::Release;
        break;
      }
      case Phase::Release: {
        const uint8_t step = cfg.swing_down_step_ms;
        if (step == 0) g_pos = center;
        else if (g_pos != center) g_pos += (center > g_pos) ? 1 : -1;
        setAngle(g_pos);
        if (g_pos != center) {
          g_step_at_ms = now + step;
          break;
        }
        // One strike complete (back at center).
        if (g_remaining > 0 && --g_remaining == 0) {
          Serial.println("[ring] done");
          stopSwinging(false);  // already centered
          return;
        }
        g_phase = Phase::Pause;  // strict pause before the next swing
        g_step_at_ms = now + cfg.swing_pause_ms;
        break;
      }
      case Phase::Pause:
        g_phase = Phase::WindUp;
        g_step_at_ms = now;  // pause elapsed — next swing starts now
        break;
      case Phase::Idle:
        break;
    }
    return;
  }

  if (g_driving && g_relax_at_ms != 0 &&
      (int32_t)(millis() - g_relax_at_ms) >= 0) {
    Serial.println("[servo] idle hold expired — relaxing (PWM off)");
    ledcWrite(PIN_BELL_PWM, 0);
    g_driving = false;
    g_relax_at_ms = 0;
  }
}

void servoSetContinuous(bool on) {
  if (!g_initialized) servoInit();
  if (on == (g_phase != Phase::Idle && g_continuous)) return;
  if (on) {
    Serial.println("[servo] continuous ring ON");
    startSwinging(-1, true);  // infinite
  } else {
    Serial.println("[servo] continuous ring OFF — recentering");
    stopSwinging(true);
  }
}

bool servoIsContinuous() { return g_phase != Phase::Idle && g_continuous; }

bool servoIsBusy() { return g_phase != Phase::Idle; }

void servoRelaxNow() {
  if (!g_initialized) servoInit();
  g_phase = Phase::Idle;
  g_continuous = false;
  g_remaining = 0;
  ledcWrite(PIN_BELL_PWM, 0);
  g_driving = false;
  g_relax_at_ms = 0;
  Serial.println("[servo] relaxed (PWM off)");
}

void servoSweep() {
  if (!g_initialized) servoInit();
  Serial.println("[sweep] driving and sweeping 60-120-90");
  ensureDriving();
  setAngle(60);
  delay(500);
  setAngle(120);
  delay(500);
  setAngle(90);
  delay(500);
  scheduleRelax();
  Serial.println("[sweep] done");
}

void servoEnterCalibration() {
  if (!g_initialized) servoInit();
  Serial.println("[servo] calibration — holding center, relax 10s after last interaction");
  g_phase = Phase::Idle;  // cancel any active ring/continuous
  g_continuous = false;
  ensureDriving();
  g_relax_at_ms = millis() + kCalibrationHoldMs;
}

void servoApplyCenterIfDriving() {
  if (!g_driving) return;
  const auto &cfg = configGet();
  setAngle(cfg.center_deg);
  g_relax_at_ms = millis() + kCalibrationHoldMs;
  Serial.printf("[servo] live center update -> %u deg\n", cfg.center_deg);
}

void ringBell(uint8_t count, uint8_t intensity) {
  if (!g_initialized) servoInit();
  if (count == 0) count = 1;
  if (intensity < BELL_INTENSITY_MIN) intensity = BELL_INTENSITY_MIN;
  if (intensity > BELL_INTENSITY_MAX) intensity = BELL_INTENSITY_MAX;

  g_amp = intensity;
  Serial.printf("[ring] count=%u intensity=%u (GPIO%d)\n", count, intensity,
                PIN_BELL_PWM);
  startSwinging((int32_t)count, false);  // finite
}
