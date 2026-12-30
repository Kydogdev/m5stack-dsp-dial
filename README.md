# SixTen / Six12 Dial

Firmware and browser-based USB configurator for the **M5Stack Dial** (ESP32-S3 / StampS3, round 240×240 touch screen, rotary encoder, bezel button) that turns it into a tactile rotary controller for the **B2 Audio SixTen** (10-channel) and **Six12** (12-channel) car audio DSPs over Bluetooth LE — plus optional wired USB or wireless BLE Android media volume control.

> **Web Flasher & Configurator:** Open **[kydogdev.github.io/m5stack-dsp-dial](https://kydogdev.github.io/m5stack-dsp-dial/)** in Chrome or Edge to flash and configure your M5Dial right from the browser.
>
> **Full Tuning Apps (Windows, macOS, Android & iOS):** Looking for EQ, crossovers, time alignment, REW Auto-EQ, and mixer tuning? See **[b2-dsp-control](https://github.com/Kydogdev/b2-dsp-control)**.
>
> **New to the M5Dial?** Start with the step-by-step **[Setup & User Guide](SETUP_GUIDE.md)** covering first-time flashing, configuring via Chrome/Edge, daily car controls, and hands-free future updates.

## Highlights

- **DSP Control over BLE:** Master volume, customizable subwoofer channels (**CH1–CH10** on SixTen or **CH1–CH12** on Six12, preserving per-channel offsets, mute, and phase), Master mute, Memory 1–6 recall, and live **DSP supply voltage** display.
- **Standalone WebSerial Configurator (`web/index.html`):** Opens directly in Chrome or Edge over USB-C (no build tools or server required) with a **live 240×240 round Dial simulator**. Pauses BLE automatically during configuration and supports scanning, picking, and test-connecting to your DSP right from the page.
- **Android Media Volume Controller (USB HID & BLE HID):** Use the Dial as a plug-and-play wired **USB-C HID** media volume/play-pause knob (zero BLE pairing, 100% BLE left for the DSP) or wirelessly via **dual-role BLE HID**, or both.
- **Fully Customizable (Saved in NVS):**
  - Enable/disable and **drag-and-drop reorder** click-through modes (`Master`, `Sub`, `Memory`, `Android Media`) — first enabled mode becomes your Home screen.
  - Custom **Memory 1–6** preset names (or leave blank to automatically display names stored in your DSP).
  - Full **RGB color customization** with 6 quick themes (`Classic Cyan`, `OEM Red`, `BMW Amber`, `Audi Ice`, `Stealth Green`, `Synthwave`), including customizable **Ready / Connected** status color.
  - Configurable **DSP voltage** position (`Bottom`, `Top`, `Under Value`), text size (`Small`, `Medium`, `Large`), and low-voltage warning threshold.
  - Configurable **Max Master / Sub dB** (up to `+6 dB`), volume step size (`0.5` / `1.0` / `2.0 dB`), jump-confirm safety limit, auto-dim, screen-black (still on), screen-always-on, buzzer volume, touch taps, knob direction, and JSON backup/restore.
- **Reliable DSP Protocol Core:** Strict reply matching, knob coalescing (newest-value-wins), whole-frame resends, BLE rebuilds, and read-back verification — host-tested on PC (357 unit test checks).
- **Hands-Free Firmware Updates:** Built-in **Reboot to Bootloader** button in the web configurator so you can re-flash over USB while the Dial stays mounted in your car.

## Project Layout

| Path | What |
|---|---|
| `lib/core/src/sixten_protocol.*` | Framing, checksum, stream parser, encoders and decoders (plain C++). |
| `lib/core/src/sixten_link.*` | Session state machine: connect, handshake, one command in flight, retries, reconnect. |
| `lib/core/src/sixten_remote.*` | Modes & ordering, newest-value-wins coalescing, safety rules, voltage polling, idle policy, gestures. |
| `src/ble_transport.*` | NimBLE Central transport (`AE30`/`AE01`/`AE02`), plus config-mode BLE scanner & DSP test-connect. |
| `src/ble_hid.*` | Dual-role BLE HID Consumer Control peripheral (wireless Android media volume & playback). |
| `src/usb_hid.*` | Native ESP32-S3 TinyUSB HID Consumer Control (wired USB-C Android/PC media volume without BLE). |
| `src/settings.*` | NVS-backed runtime settings + JSON serialization. |
| `src/web_config.*` | USB WebSerial JSON configuration handler & software reboot to bootloader. |
| `src/ui.*` | Round 240×240 M5GFX sprite UI (custom colors, voltage overlay, dynamic sub labels, Media screen). |
| `src/hw.*` | Quadrature encoder ISR, power hold, light sleep and wake. |
| `src/main.cpp` | Wiring, NVS, input handling, and main loop. |
| `src/config.h` | Default user settings (overridden at runtime by NVS / WebSerial configurator). |
| `web/index.html` | Standalone browser configurator + 1-click ESP Web Tools firmware flasher with live 240×240 Dial simulator. |
| `web/firmware/` | Prebuilt merged ESP32-S3 binary (`sixten-dial-merged.bin`) & ESP Web Tools `manifest.json` for GitHub Pages flashing. |
| `scripts/build_web_firmware.py` | Rebuilds firmware and refreshes `web/firmware/sixten-dial-merged.bin` in one command. |
| `index.html` | GitHub Pages entry page redirecting straight to `web/index.html`. |
| `host_test/` | PC tests: MSVC unit tests (`test_core.cpp`, 357 checks) and Python simulator bridge. |
| `SETUP_GUIDE.md` | Full beginner guide for unboxing, flashing, configuring, and troubleshooting. |

## Quick Build & Flash

- **No-install browser flash:** Enable **GitHub Pages** (`Settings → Pages → Deploy from main / root`) and open the site in Chrome/Edge — click **Install Firmware** in Section 8!
- **Build from source** (requires Python 3 + PlatformIO: `python -m pip install platformio`):

```powershell
python -m platformio run                    # build firmware
python -m platformio run -t upload          # flash over USB-C
python scripts/build_web_firmware.py        # build + refresh web/firmware/sixten-dial-merged.bin
python -m platformio device monitor         # serial log (115200)
```

- **Platform:** pioarduino `espressif32` 54.03.20 (Arduino core 3.2, ESP-IDF 5.4), pinned in `platformio.ini`.
- **Board:** `m5stack-stamps3` (ESP32-S3, 8 MB flash, TinyUSB composite CDC + HID).
- **Libraries:** `M5Unified` (`^0.2.7`) and `NimBLE-Arduino` (`^2.3.0`).
- **First-time flash on a brand-new M5Dial:** Hold the small **G0/Boot** button on the orange StampS3 module on the back while plugging in USB-C (screen stays black), then run `python -m platformio run -t upload`. See [SETUP_GUIDE.md](SETUP_GUIDE.md) for full details.

## PC Unit Tests

```powershell
host_test\build.bat              # MSVC: builds test_core.exe & sim_client.exe and runs 357 unit checks
python host_test\sim_bridge.py   # optional: runs C++ Link+Remote vs sixten-tool SimDsp with fault injection
```

## License

[MIT](LICENSE)
