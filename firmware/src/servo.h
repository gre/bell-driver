#pragma once

#include <Arduino.h>

// Pinout. The bell's SG90 signal wire is on the header silk-screened "D0",
// which is GPIO0 on this ESP32-C6 board. Servo V+ / GND go straight to the
// board's 5V / GND — there is NO power gate, so the firmware instead stops
// emitting PWM pulses when idle (see servoTick) to let the servo relax
// rather than buzz/hold at center.
#define PIN_BELL_PWM          0

// PWM — standard hobby-servo timing.
#define SERVO_FREQ_HZ         50
#define SERVO_RESOLUTION_BITS 14
#define SERVO_PERIOD_US       20000
#define SERVO_MIN_US          600
#define SERVO_MAX_US          2400
#define SERVO_MID_DEG         90

// Intensity is the angular amplitude of a strike, in degrees. Capped at 50 to
// keep the SG90 within its safe range and avoid mechanical stress.
#define BELL_INTENSITY_MIN    5
#define BELL_INTENSITY_MAX    50

// Time we drive the servo at center after starting PWM from relaxed, before
// the first strike — lets the arm physically reach center first.
#define PWM_WARMUP_MS                      300

// How long the servo keeps holding center after the last ring before we stop
// the PWM and let it relax. Back-to-back rings within this window reuse the
// same warm-up and never relax in between.
#define IDLE_RELAX_MS                      1500

void servoInit();

// Pump the non-blocking swing engine + the deferred relax. Call from loop().
void servoTick();

// Start ringing the bell `count` times with angular amplitude `intensity`
// (5-50). NON-BLOCKING: the motion (wind-up, snap, then a Swing Pause between
// strikes) is stepped from servoTick(). Same engine as continuous mode, just a
// finite strike count.
void ringBell(uint8_t count, uint8_t intensity);

// Continuous ring: the same swing engine with an infinite strike count, until
// turned off (or the safety timeout fires). center / intensity / swing steps /
// swing pause are all read live, so the sliders retune it on the fly.
void servoSetContinuous(bool on);
bool servoIsContinuous();

// True while a finite or continuous ring is in progress.
bool servoIsBusy();

// Diagnostics.
void servoRelaxNow();      // stop everything + PWM immediately (servo goes limp).
void servoSweep();         // sweep 60->120->90 without striking.

// Calibration: drive the servo to its configured center and hold for 10 s so
// the user can verify alignment and tweak the center slider live. Each
// interaction (button press, center slider change) resets the 10 s window.
void servoEnterCalibration();

// If PWM is currently running, snap to the newly configured center and extend
// the calibration window. No-op when the servo is relaxed.
void servoApplyCenterIfDriving();
