# SixTen / Six12 Dial — Setup & User Guide

A step-by-step guide for flashing and configuring an **M5Stack Dial** as a rotary remote for the **B2 Audio SixTen** (10-channel) or **Six12** (12-channel) car audio DSP — with optional wired USB or wireless Bluetooth Android media volume control.

---

## What You Need

- **M5Stack Dial** (ESP32-S3 / StampS3)
- **USB-C data cable** *(make sure it supports data, not a charge-only cable)*
- **Windows, macOS, or Linux PC**
- **Google Chrome** or **Microsoft Edge** *(required for the USB WebSerial configurator; Firefox and Safari do not support Web Serial)*
- **B2 Audio SixTen or Six12 DSP** *(keep the B2 phone app closed/disconnected while pairing — the DSP only accepts one BLE connection at a time)*

---

## Step 1: First-Time Firmware Flash

You have **two ways** to install the firmware — **Option A (Browser)** requires zero software installation!

### Option A: 1-Click Browser Flash (Recommended — No Python or PlatformIO Needed)

1. **Put the brand-new M5Dial into ESP32-S3 download mode:**
   - Unplug the USB-C cable from the M5Dial.
   - Flip the Dial over and press & **hold** the small **G0 / Boot button** on the orange **StampS3** module on the back *(not the front bezel button and not the side reset pinhole)*.
   - While still holding it, **plug the USB-C cable** into your PC and the Dial. Keep holding for ~2 seconds, then release.
   - The screen should stay **completely black** — that confirms it is in download mode.
2. Open **[kydogdev.github.io/m5stack-dsp-dial](https://kydogdev.github.io/m5stack-dsp-dial/)** in **Google Chrome** or **Microsoft Edge**.
3. Scroll to **Section 8 (Install / Update Firmware)** and click **Install Firmware**.
4. Select the Dial's COM port in the browser popup and click **Install SixTen / Six12 Dial Firmware**.
5. Once flashing reaches 100%, **unplug and replug** the USB-C cable (without holding any buttons) so the Dial boots into the new firmware.

---

### Option B: Build & Flash from Source (PlatformIO)

1. Install **Python 3** from [python.org](https://www.python.org/downloads/) *(Windows: check **"Add Python to PATH"**)*.
2. Install PlatformIO:
   ```powershell
   python -m pip install platformio
   ```
3. Put the M5Dial into download mode (hold the orange StampS3 **G0/Boot** button while plugging in USB-C, wait ~2 seconds, release — screen stays black).
4. In the `m5dial` project folder, run:
   ```powershell
   python -m platformio run -t upload
   ```
5. Once you see **`[SUCCESS]`** / **`Hash of data verified`**, **unplug and replug** the USB-C cable (without holding any buttons) to boot the new firmware.

> **Windows COM Port Note:** Because this firmware enables composite USB (Serial + USB HID), Windows will assign a fresh COM port number once the new firmware boots. That is completely normal.

---

## Step 2: Configure Your Dial via the Web Page

All settings are saved permanently in the Dial's flash memory (NVS) — no editing code or recompiling needed!

1. Plug the booted M5Dial into your PC via USB-C.
2. Double-click **`web/index.html`** to open it in **Google Chrome** or **Microsoft Edge** *(works completely offline; no server required)*.
   - You can also play with colors, layouts, and modes in the **Live 240×240 Dial Preview** before even connecting USB.
3. Click **Connect USB Dial** at the top right and select the Dial's COM port from the browser popup.
   - The Dial screen switches to **`CONFIG MODE`** and **pauses Bluetooth** automatically so you can scan and configure cleanly.

### Walkthrough of Each Settings Section

#### 1. DSP Bluetooth Connection
- **Make sure the B2 Audio app on your phone is closed/disconnected first.**
- Click **Scan for DSPs** — your DSP should appear as `Car Music(BLE)` with a **`SixTen / AE30`** badge.
- Click **Select & Save** to lock the Dial to that DSP's Bluetooth address (or click **Forget DSP** anytime to return to auto-scan).
- Click **Test Connect** to verify the handshake right from the page — it reports the DSP's ProId, firmware version, live battery voltage, master volume, and reads any preset names stored in your DSP.
- **Six12 (Six Twelve) Users:** Both SixTen (`0xF135`, 10 ch) and Six Twelve (`0xF137`, 12 ch) are accepted automatically out of the box (`AUTO`). If a future revision ever uses a different ProId, enter it (or `0000` for Any) under **Section 8 → Accepted DSP ProId**.

#### 2. Click-Through Features, Order & Android Media Controller
- **Enable / Disable & Reorder Modes:** Check or uncheck **Master Volume**, **Subwoofer**, **Memory Presets**, and **Android Media (USB / BLE)**. Drag rows (or use **↑ / ↓**) to set the exact tap-cycle order.
  - The **first enabled mode** is marked **`Home`** — it is the screen the Dial boots to and auto-returns to when idle.
- **Media Controller Connection** *(if Android Media is enabled)*:
  - **USB HID Only (Wired — No BLE HID)** *(recommended for Android head units/phones connected by USB-C)*: Plug-and-play USB volume & media control with zero Bluetooth pairing, leaving 100% of BLE dedicated to the DSP.
  - **Bluetooth LE Only (Wireless HID)**: Wireless media control when powered from a dumb 5V charger. Pair with `SixTen Dial` (or your custom BLE name) in Android Bluetooth settings.
  - **Both (USB + BLE)**: Supports both wired and wireless simultaneously.
- **Media Mode Long-Press:** Choose whether holding the button in Media mode triggers **Play/Pause**, **Android Media Mute**, or **DSP Master Mute**.

#### 3. Audio Limits, Subwoofer Channels & Memory Names
- **Max Master Volume (`-20` to `+6 dB`)** & **Max Sub Volume (`-20` to `+6 dB`)**: Safety ceiling the knob won't exceed. *(If the DSP is already above your cap from the phone app, the Dial won't force it down — it just won't raise it further.)*
- **Volume Step per Click:** Choose `0.5 dB` (fine), `1.0 dB` (standard), or `2.0 dB` (fast).
- **Jump-Confirm Rise Limit:** If you spin the knob up by more than this amount in one burst (default `+6 dB`), the Dial pauses in amber with **`PRESS TO CONFIRM`** so you can't accidentally blast your speakers. Set to `0` to disable.
- **Subwoofer Channels (CH1–CH12):** Click any 1 or more channels to control together (e.g., `CH9 + CH10` on a SixTen, or `CH11 + CH12` on a Six12). Each channel's relative level offset, mute, and phase are automatically preserved.
- **Memory Preset Names (Memory 1–6):** Leave blank to display whatever names are saved inside your DSP, or type custom names (up to 20 characters) to override them on the Dial. Switch the live preview to **Memory** and click **M1–M6** to preview each one.

#### 4. Screen & Power Timeouts
- **Screen Always On:** Prevents the screen from ever turning black *(auto-dim still works if enabled)*.
- **Auto-Dim After Use:** Seconds before dimming backlight (`0` = never dim).
- **Screen Black (Still On) Timeout:** Seconds before blanking the screen while staying awake and connected (`0` = never). The first tap, touch, or knob turn only wakes the screen without changing volume.
- **Normal & Dim Brightness:** Adjust daytime and nighttime brightness.
- **Mode Auto-Return to Home:** Returns from secondary modes back to your `Home` mode after idle (`0` = stay on whichever mode you picked).
- **BLE Idle Disconnect:** Set to `0` (**Always Connected**) for dedicated car USB power, or e.g. `30 s` so the Dial releases the DSP when idle and lets your phone's B2 app connect.
- **Sleep Timeout & Style:** Keep at `0` (**Never**) for car USB power; set a timeout if running on an internal battery.

#### 5. DSP Voltage Display
- Toggle real-time supply voltage read directly from the DSP (`0x2001`).
- Pick **Screen Location** (`Bottom`, `Top`, or `Under Value`) and **Text Size** (`Small`, `Medium`, `Large`) — watch the live simulator update as you tweak!
- Set a **Low-Voltage Warning** threshold (e.g. `11.8 V`) so the readout turns amber/red if car voltage dips.

#### 6. Display Colors & Sound
- Pick a one-click **Theme Preset** (`Classic Cyan`, `OEM Red`, `BMW Amber`, `Audi Ice`, `Stealth Green`, `Synthwave`) or customize every individual color — including **Master**, **Sub**, **Memory**, **Media**, **Voltage**, **Ready / Connected**, **Main Text**, **Arc Track**, and **Background**.
- Toggle **Buzzer Beeps** and set **Beep Volume**.

#### 7. Input & Controls
- **Flip Knob Direction** if clockwise turns volume down instead of up.
- **Touch-Screen Taps** — turn off if you accidentally brush the screen while driving (the physical front bezel button still works).
- **Single-Tap Cycles Modes** (instant response) vs. **Multi-Tap** (1/2/3/4 taps jump straight to each mode in your configured order).

#### 8. Saving & Backups
- Click **Save to Dial** to write changes without leaving Config Mode, or **Save & Exit Config** to save and immediately return the Dial to normal operation.
- Use **Export JSON** / **Import JSON** anytime to back up your configuration or copy it to another Dial.

---

## Step 3: Daily Use in the Car

| Control | Action |
|---|---|
| **Turn Knob** | Adjust Master volume, Sub level, scroll Memory 1–6, or adjust Android Media volume |
| **Single Tap** *(bezel button or screen)* | Cycle to next enabled mode (or confirm a jump / confirm Memory load) |
| **Long Press** *(0.7 s default)* | Toggle Master **MUTE ALL** (or your configured Media action when in Media mode) |
| **Memory Recall** | Tap to `MEMORY` → turn knob to pick a preset → tap once (`TAP AGAIN TO LOAD`) → tap again within 4 s to load *(turning knob cancels)* |
| **Black Screen Wake** | First press, touch, or knob turn turns the screen back on without changing volume |

---

## Step 4: Future Firmware Updates (Hands-Free While Mounted!)

Once this firmware is installed, you **do not need to unmount the Dial or press the back button** for future updates:

1. Plug USB-C into your PC and connect in the web configurator (GitHub Pages or local `web/index.html`).
2. Scroll to **Section 8 (Advanced BLE & Diagnostics)** and click **Reboot to Bootloader**.
   - The Dial automatically switches to ESP32-S3 download mode over USB.
3. Click **Install Firmware** right next to it in Chrome/Edge *(or run `python -m platformio run -t upload`)* — it flashes and automatically reboots right back into your firmware, preserving all your saved settings!

---

## Troubleshooting

- **"DSP not found" or Test Connect fails:**
  The SixTen / Six12 only supports **one BLE connection at a time**. Close/disconnect the B2 Audio app on your phone, wait 2–3 seconds, and retry.
- **"Unsupported ProId" (Six12 or different revision):**
  Click **Test Connect** in `web/index.html` to see the 4-digit hex ProId reported by your DSP, then enter it (or `0000` for Any) under **Section 8 → Accepted DSP ProId (Hex)** and click **Save & Exit Config**.
- **WebSerial won't connect / no port appears:**
  Make sure you are using **Chrome or Edge**, using a **USB-C data cable**, and no other app (like PlatformIO Serial Monitor or another browser tab) is holding the COM port open.
- **Dial stayed on `CONFIG MODE` after closing the browser tab:**
  Just tap the Dial's front bezel button — it exits Config Mode cleanly and resumes normal operation.
- **Android Media says `Plug into USB`:**
  You're in `USB HID Only` mode and plugged into a power-only USB charger. Plug into an Android USB data port (head unit or phone via OTG), or switch **Media Controller Connection** to **Bluetooth LE Only** in Section 2.
- **Knob turns the wrong direction:**
  Toggle **Flip Knob Direction** in Section 7 and save.
- **Factory reset / forget DSP without a PC:**
  Hold the front bezel button through power-on for 4 seconds until **`DSP forgotten`** appears.
