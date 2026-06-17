# bell-driver

**Ring a real bell from Home Assistant.** Firmware for an **ESP32-C6** that drives a single **SG90 servo** to strike a bell, exposed to Home Assistant over MQTT with auto-discovery — no YAML, no custom integration.

![platform](https://img.shields.io/badge/platform-ESP32--C6-blue)
![framework](https://img.shields.io/badge/framework-Arduino%20%2F%20PlatformIO-orange)
![license](https://img.shields.io/badge/license-GPL--3.0-green)

It's a single-bell cousin of the two-bell `ring-my-tibetan-clock` project — same PlatformIO + Arduino + [pioarduino](https://github.com/pioarduino/platform-espressif32) stack and wind-up/snap ring motion, trimmed to one bell with no servo power gate.

## Features

- **Home Assistant auto-discovery** — shows up as a "Bell" device with buttons, a switch, and tuning sliders; nothing to configure by hand.
- **Wind-up + snap strike** — the servo winds away from the bell, then snaps back through it, for a real chime rather than a buzz.
- **One ring or a continuous roll** — ring N times, or flip a switch for non-stop ringing, both driven by the same engine.
- **Live tuning** — intensity, center trim, swing speed, and the pause between strikes are all adjustable from HA while it runs.
- **Safety auto-stop** — continuous mode shuts itself off after a configurable timeout so it can't ring forever.
- **Robust networking** — WiFi auto-reconnect with backoff, MQTT last-will availability, settings persisted to flash (NVS).

## How it works

A single strike is a **wind-up then a snap**: the arm rotates slowly away from the bell (storing energy), then whips back through it. `Ring` (a finite count) and `Continuous Ring` (infinite) use the **same non-blocking engine** — each strike is `wind-up → snap → pause`, repeated:

```
       ┌── wind-up (Swing Up Step) ──┐
center ─────────────────────────────► center + Intensity
       ◄───── snap (Swing Down Step, 0 = instant = the strike) ─────┘
       … wait Swing Pause … then repeat (N times, or forever)
```

Set **Swing Pause** to `0` for back-to-back ringing with no gap (a rapid roll); raise it to space strikes out.

## Hardware

### Bill of materials

| Item | Notes |
|------|-------|
| ESP32-C6 dev board | AliExpress "WIFI6 RE:1.0" or any ESP32-C6 DevKitC; native USB-Serial/JTAG |
| SG90 micro servo | any 9 g hobby servo with standard 50 Hz signaling |
| **470–1000 µF capacitor** (6.3 V+) | across the servo rail — see the power note below |
| Bell + servo arm/mount | the mechanical bit; a striker arm on the servo horn |
| USB-C cable | power + flashing |

### Wiring

| ESP32-C6 | → | SG90 |
|----------|---|------|
| `D0` (GPIO0) | → | signal (orange) |
| `5V` | → | V+ (red) |
| `GND` | → | GND (brown) |

```
 ESP32-C6                          SG90 servo
   D0 (GPIO0) ─────────────────────► signal
   5V ───────────┬─────────────────► V+
                 │
              [ 470µF ]   ← across V+/GND, close to the servo
                 │
   GND ──────────┴─────────────────► GND
   USB-C ── host (power + flashing)
```

> ### ⚠️ Power note — read this first
> An SG90 run straight off the board's `5V` pin (USB VBUS) draws enough inrush that the board **browns out and cold-reboots the instant the servo moves**. Fix it with **one** of:
> - a **470–1000 µF capacitor** across the servo's V+/GND, as close to the servo as possible (cheapest, usually enough for one SG90);
> - a **separate 5 V supply** (≥ 1 A) for the servo, with its ground tied to the board's ground;
> - a stronger USB source than a laptop port.
>
> The firmware itself is fine — it relaxes the servo (stops PWM) when idle so it doesn't buzz, and never moves the servo at boot. This is purely a power-delivery limit.
>
> Note: the board's white LED is a hardwired power indicator and can't be turned off in firmware.

## Build & flash

Requires [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html). First build downloads the ESP32-C6 toolchain (~2 min).

```sh
cd firmware
cp private_config.ini.template private_config.ini   # then fill in WiFi + MQTT
export PATH="$HOME/.platformio/penv/bin:$PATH"

pio run                                                   # build
pio run -t upload --upload-port /dev/cu.usbmodemXXXX      # flash
pio device monitor --port /dev/cu.usbmodemXXXX --echo     # serial console @ 115200
```

`private_config.ini` is gitignored. It injects the build-time secrets `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST`, `MQTT_PORT`, `MQTT_USER`, `MQTT_PASSWORD`, `MQTT_CLIENT_ID` (see the template for the exact format).

To bring up the servo without networking, set `ENABLE_NETWORKING=0` in `platformio.ini` — it builds cleanly with empty secrets.

## Home Assistant

Once flashed and connected to your MQTT broker, the device appears via discovery as **Bell** — no configuration needed.

| Entity | Type | Range / default | Purpose |
|--------|------|-----------------|---------|
| Ring | button | – | Ring `Count` times with the current settings |
| Continuous Ring | switch | – | Ring non-stop until off (or the timeout fires) |
| Calibrate | button | – | Hold the servo at center for 10 s to align the arm |
| Intensity | number | 5–50° / 25 | Strike amplitude |
| Count | number | 1–9 / 1 | Strikes per `Ring` press |
| Center | number | 60–120° / 90 | Neutral position (mechanical trim) |
| Swing Up Step | number | 0–30 ms/° / 20 | Wind-up speed (per degree) |
| Swing Down Step | number | 0–10 ms/° / 0 | Release speed; `0` = instant snap = the strike |
| Swing Pause | number | 0–3000 ms / 500 | Pause between strikes; `0` = back-to-back |
| Continuous Timeout | number | 0–60 min / 5 | Auto-stop for Continuous Ring; `0` = no limit |

All amplitude/timing values are read **live**, so you can retune while it rings. Settings persist across reboots (stored in flash).

`button.press` rings with the current slider values. Publish a JSON body to override for a single press:

```yaml
actions:
  - action: mqtt.publish
    data:
      topic: homeassistant/button/bell/ring/command
      payload: '{"intensity": 30, "count": 3}'
```

### Example automation — hourly chime, daytime only

```yaml
alias: Bell — hourly chime (daytime only)
triggers:
  - trigger: time_pattern
    minutes: 0
conditions:
  - condition: state
    entity_id: sun.sun
    state: above_horizon
actions:
  - action: button.press
    target:
      entity_id: button.bell_ring
mode: single
```

## Serial console

115200 baud (`pio device monitor --echo`). Same actions as MQTT, plus diagnostics:

| Command | Action |
|---------|--------|
| `r` | Ring with the saved intensity / count |
| `r 30 3` | Ring, override to intensity 30, 3 strikes |
| `m 1` / `m 0` | Continuous ring on / off |
| `t <min>` | Set the continuous auto-stop timeout |
| `s` | Sweep the servo 60→120→90 (no strike) |
| `c` | Calibration hold |
| `x` | Relax the servo now (stop PWM) |
| `?` | Help |

## Project layout

```
firmware/
├── platformio.ini              pioarduino fork, esp32-c6-devkitc-1
├── private_config.ini.template WiFi/MQTT secrets (copy → private_config.ini)
└── src/
    ├── main.cpp                init order, loop, serial console
    ├── servo.{h,cpp}           the swing engine (ring + continuous)
    ├── config.{h,cpp}          NVS-persisted settings
    ├── wifi_conn.{h,cpp}       WiFi STA + reconnect backoff
    └── mqtt.{h,cpp}            PubSubClient + Home Assistant discovery
```

See [`CLAUDE.md`](CLAUDE.md) for the architecture in depth — the swing-engine state machine, the MQTT topic map, and the power/LED findings from bring-up.

## License

[GPL-3.0](LICENSE).
