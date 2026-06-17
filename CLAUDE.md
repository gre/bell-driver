# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

PlatformIO + Arduino firmware for an **ESP32-C6** that drives a single **SG90 servo** to strike a bell, controllable from Home Assistant over MQTT. The firmware lives under `firmware/`.

The stack and module layout are adapted from `similar-project-reference/ring-my-tibetan-clock/` — a **two-bell** ancestor of this project. Treat that directory as a style/architecture reference only (it is gitignored and not part of this repo); this project is single-bell and has its own simplifications. Do not copy its two-bell `[2]`-array config or its MOSFET rail-power manager.

## Hardware (confirmed with the user)

- **MCU**: ESP32-C6 (RISC-V, WiFi 6) — a generic AliExpress board (silk "WIFI6 RE:1.0"). Enumerates as a **native USB-Serial/JTAG** device (`/dev/cu.usbmodem101`), which is why `platformio.ini` sets `ARDUINO_USB_CDC_ON_BOOT=1` (Serial rides the on-chip USB CDC).
- **Servo**: 1× SG90. Signal on the header silk-screened **"D0" = GPIO0** (`PIN_BELL_PWM` in `src/servo.h`). Driven by LEDC at 50 Hz, 14-bit, 600–2400 µs pulse.
- **Power**: servo V+/GND go **straight to the board's 5V/GND — there is NO MOSFET power gate.** This is the key divergence from the reference design. The firmware can't cut servo power, so instead it **stops emitting PWM (writes duty 0) when idle** to let the servo relax rather than buzz/hold at center.
- **Status LEDs**: **none usable**, so there is no LED layer in the firmware. The board's white LED is a hardwired power indicator (not on any GPIO); the onboard WS2812 on GPIO8 does **not** respond to `rgbLedWrite()` on this clone (verified empirically — nothing lit even at brightness 80). "Is it alive / connected" is observed via Home Assistant's `availability` topic instead. (A `leds` module existed during bring-up and was removed once we confirmed no LED responds — re-add a small module if you move to a board with a real LED.)

> Avoid GPIO8/9/15 for new peripherals — they are ESP32-C6 strapping pins. GPIO12/13 are the native USB D-/D+.

### ⚠️ Power delivery — known limitation (verified on hardware)

Running the SG90 off the board's 5V pin **= USB VBUS** browns out the board: the moment PWM starts and the servo seeks center, VBUS sags below the chip's POR threshold and it cold-boots. Confirmed via `esp_reset_reason()` → `ESP_RST_POWERON` (1), **not** `ESP_RST_BROWNOUT` — i.e. the rail fully collapses, so disabling the brownout detector would not help. With the servo **unplugged**, `s`/`r` run to completion with no reset, and WiFi/MQTT are rock-solid. This is purely a current/power-delivery problem, not firmware:

- **Fix**: a 470–1000 µF cap across the servo V+/GND (absorbs inrush), and/or a separate 5V supply for the servo with common ground, and/or a stronger USB source than a laptop port.

The boot banner prints the reset reason — watch for `BROWNOUT`/`power-on` there when diagnosing field resets.

## Build / flash / monitor

PlatformIO core is at `/Users/gre/.platformio/penv/bin/pio` (v6.1.19). Run from `firmware/`:

```sh
cd firmware
/Users/gre/.platformio/penv/bin/pio run                                       # build
/Users/gre/.platformio/penv/bin/pio run -t upload --upload-port /dev/cu.usbmodem101
/Users/gre/.platformio/penv/bin/pio device monitor --port /dev/cu.usbmodem101 --echo  # 115200, Ctrl+C to exit
```

The platform is the **pioarduino** fork (`platform = https://github.com/pioarduino/...`), not upstream Espressif — upstream doesn't ship an Arduino core new enough for the C6. First build downloads the toolchain (~2 min) and the env is `esp32-c6-devkitc-1`.

If `upload` reports "could not open port", a serial monitor is holding it — close it first.

## Configuration & secrets

`platformio.ini` pulls secrets from `firmware/private_config.ini` via `extra_configs`. That file is **gitignored**; copy the template on a fresh checkout:

```sh
cp firmware/private_config.ini.template firmware/private_config.ini
```

Defines (backslash-escape the quotes — PlatformIO must pass literal `"` to the preprocessor): `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST`, `MQTT_PORT`, `MQTT_USER`, `MQTT_PASSWORD`, `MQTT_CLIENT_ID`.

Compile-time toggles in `platformio.ini`:
- `ENABLE_NETWORKING=1` — set to `0` to strip WiFi/MQTT for pure servo bring-up (builds cleanly with empty secrets).

The networking modules also guard each `*_HOST`/`*_SSID` with `#ifndef`, so an empty `private_config.ini` compiles; it just logs "no SSID/broker configured" and won't connect.

## Architecture

Each module exposes a `Begin/Init` + `Tick` pair so `loop()` stays a flat pump and nothing blocks the main loop except the ring itself. Init order and the loop pump live in `src/main.cpp`.

- **`servo.{h,cpp}`** — PWM + the ring algorithm. Owns the "is PWM running / when to relax" state.
- **`config.{h,cpp}`** — NVS-persisted runtime config (`Preferences` namespace `"bell"`). Single set of scalars (intensity/count/center/swing_up/swing_down/cycle). `kSchemaVersion` — bumping it wipes stored values back to defaults on next boot. Values are clamped on load and only re-written to flash if clamping actually changed something.
- **`wifi_conn.{h,cpp}`** — WiFi STA with exponential reconnect backoff (10/30/60/120/300 s).
- **`mqtt.{h,cpp}`** — PubSubClient + ArduinoJson: HA auto-discovery, command dispatch, availability LWT.

### The swing engine (non-obvious — preserve when changing)

`Ring` (finite count N) and `Continuous Ring` (infinite) are **one unified, non-blocking state machine** in `servo.cpp` (`enum Phase { Idle, WindUp, Release, Pause }`), stepped from `servoTick()` — *not* a blocking loop. A "swing" = one strike = wind-up then snap. Per tick it advances one degree (or snaps when the step is 0) and on phase boundaries moves `WindUp → Release → Pause → WindUp`:

1. `startSwinging(remaining, continuous)` — `ensureDriving()` (writes center, waits `PWM_WARMUP_MS` on a cold start), then sets `g_remaining` (`< 0` = infinite) and enters `WindUp`. `ringBell(count, intensity)` captures the amplitude and calls it with `remaining = count`; `servoSetContinuous(true)` calls it with `remaining = -1`.
2. **WindUp**: `center → center+amp` at `swing_up_step_ms` per degree (continuous reads `intensity` live; a finite ring uses its captured `g_amp`).
3. **Release**: `center+amp → center` at `swing_down_step_ms` per degree (default 0 = instant snap = *the strike*). On reaching center, one strike is done: decrement `g_remaining`; if it hits 0, stop (already centered) and schedule relax; otherwise enter Pause.
4. **Pause**: wait `swing_pause_ms` (the single configurable inter-strike pause — `0` = back-to-back, which is the rapid continuous roll), then back to WindUp.

On finish/stop, `scheduleRelax()` cuts PWM `IDLE_RELAX_MS` (1.5 s) later from `servoTick()`. Because the engine is non-blocking, the loop keeps pumping MQTT/serial throughout — switching Continuous off, or the auto-stop timeout, lands immediately. Set `swing_up_step_ms = 0` and `swing_down_step_ms > 0` to flip which swing strikes the bell.

### MQTT / Home Assistant

Auto-discovery under the `homeassistant/...` prefix; everything is one HA device "Bell" (`identifiers: ["bell"]`). Entities: **2 buttons** (`Ring`, `Calibrate`) + **1 switch** (`Continuous Ring`) + **7 number sliders** (Intensity, Count, Center, Swing Up Step, Swing Down Step, Swing Pause, Continuous Timeout) + an availability binary sensor.

**Continuous Ring** (`switch/bell/continuous`, payloads `ON`/`OFF`) just starts the shared swing engine with an infinite count (see *The swing engine*). It reads all timing/amplitude config live. While any ring is in progress (`servoIsBusy()`), `Ring` presses are ignored (guard in `doRing`); switching continuous off recenters and relaxes.

**Auto-stop / state sync.** Continuous mode auto-stops after **Continuous Timeout** minutes (`continuous_timeout_min`, NVS key `cto`, default 5, `0` = no limit) — checked against `g_cont_start_ms` inside the stepper. The switch state is published from a **single transition detector in `loop()`** (`mqttPublishContinuous`), so manual toggles, the serial `m` command, *and* the auto-stop timeout all flip HA's switch through one path. State is also republished on reconnect so HA doesn't show a stale ON after a reboot. `cto` was added without bumping `kSchemaVersion` (a missing NVS key just returns the default), so the new field didn't wipe existing tuned values.

- `button/bell/ring/command` — empty/`"PRESS"` body rings with the saved slider values; a JSON body `{"intensity":30,"count":3}` overrides per-press.
- `number/bell/<name>/{config,state,set}` — slider config/state/command; state is retained.
- `binary_sensor/bell/availability` — `online`/`offline`, retained. **LWT** publishes `offline` on unclean disconnect — HA depends on it.

Gotchas baked into `mqtt.cpp` (keep them):
- `setBufferSize(1024)` is called **before** `connect()` — discovery payloads exceed the 256 B default and a later call has no effect ([PubSubClient #764]).
- `setKeepAlive(60)` so a multi-second ring doesn't trip the keepalive.
- Ring commands are **deferred to the main loop** via `mqttConsumePendingRing()`, not run inside the MQTT callback — ringing in the callback would starve `client.loop()` for seconds. (Calibrate is quick, so it runs in-callback.)

**Ring serialization (no overlapping cycles).** Rings are now non-blocking (the swing engine), so overlap is prevented differently: `doRing()` ignores a new ring while `servoIsBusy()`. A ring runs to completion; a press during it is dropped (the MQTT callback still buffers a single latest-wins `g_pending`, but `doRing` no-ops it if busy). The device stays MQTT-responsive throughout — that responsiveness is exactly what lets Continuous be switched off and the auto-stop fire mid-ring.

**Status / switch state are published from `loop()` transition detectors**, not from `doRing`: a `servoIsBusy()` edge publishes `binary_sensor/bell/state` ringing/idle, and a `servoIsContinuous()` edge publishes the switch `ON`/`OFF` (`mqttPublishContinuous`). One path each, so finite rings, manual/serial toggles, and the auto-stop timeout all report correctly.

## Serial console

115200 baud. Commands: `r` (ring with saved values), `r 30 3` (override intensity 30, 3 strikes), `s` (sweep 60→120→90, no strike), `c` (calibration hold), `m 1`/`m 0` (continuous ring on/off), `t <min>` (set continuous auto-stop timeout), `x` (relax servo now — also cancels continuous), `?` (help).
