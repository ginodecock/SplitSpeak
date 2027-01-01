<p align="center">
  <img src="splitspeak-logo.svg" alt="SplitSpeak logo" width="128" />
</p>

<h1 align="center">SplitSpeak</h1>

<p align="center">
  <strong>Hands-free, talking laser timing gate for track intervals and tempo runs.</strong><br/>
  Built on an STM32 NUCLEO-C5A3ZG, FreeRTOS, LwIP, a VL53L1X Time-of-Flight laser sensor, 16 kHz PCM voice audio, and Node-RED / Google Sheets telemetry.
</p>

<p align="center">
  Featured in Elektor Magazine: <a href="https://www.elektormagazine.com/labs/splitspeak-track-sporting-split-times">SplitSpeak: Track sporting split times</a><br/>
  Watch the track demo on YouTube: <a href="https://youtu.be/JUypA_p6Ma8">SplitSpeak 16 kHz PCM Voice Demo</a> &bull;
  <a href="https://github.com/ginodecock/SplitSpeak/releases/tag/V4">GitHub V4 Release</a>
</p>

---

Set SplitSpeak down at the finish line, press Start, and run. Every time you cross the 40 cm laser gate, SplitSpeak measures your lap down to FreeRTOS tick precision, announces your split time aloud through its built-in amplified speakers, and streams the session to the cloud for instant Slack/smartwatch alerts and automatic Google Sheets logging—no phone in hand, no manual stopwatch taps, and no guessing your pace mid-workout.

<p align="center">
  <img src="documentation/SplitSpeak_Front.jpeg" alt="SplitSpeak front panel with VL53L1X sensor" width="820" />
</p>

## Why SplitSpeak?

- **Zero-touch interval timing** — Simply run past the gate; an optical Time-of-Flight laser beam detects each pass automatically.
- **Immediate voice coaching** — Speaks startup, network-ready, `"3, 2, 1, go"` countdown, and every lap split aloud using 16 kHz 8-bit PCM audio clips over `DAC1` into an onboard TDA1010A stereo amplifier.
- **Environment-aware calibration** — Adapts to bright outdoor tracks or indoor walls with a two-stage empty-gate ambient + runner-profile calibration before every session.
- **Live cloud logging & alerts** — Non-blocking JSON session events (`start`, `lap`, `stop`) flow via Node-RED to Slack notifications and auto-generated per-session Google Sheets tabs.
- **Self-contained for the track** — Custom 3S Li-ion BMS/charger and an internal Raspberry Pi Ethernet/Wi-Fi gateway tethered to an iPhone provide portable power and internet anywhere.

---

## 1. How It Works: Calibration, Detection & Telemetry

The full end-to-end flow—from boot calibration and runner pass detection through voice playback and cloud logging—is captured below (also saved in [documentation/splitspeak-flow.md](documentation/splitspeak-flow.md)):

```mermaid
flowchart TD
  subgraph BOOT["1. Boot & Initialization"]
    PWR["3S Li-ion BMS / Power On"] --> SYS["mx_system_init & app_init (LwIP, SNTP, SplitQueue)"]
    SYS --> SPK_BOOT["audio_speak_startup: startup.wav -> PA4 DAC1 -> TDA1010A Speakers"]
    SYS --> NET_UP["internet_connected_task: SNTP synced -> PA5 LED + connected.wav"]
    SPK_BOOT --> TOF_INIT["vl53l1_init (Short Mode, 20 ms Budget, >= 0.5 MCPS)"]
    TOF_INIT --> AMB_CAL["2 s Empty-Gate Ambient Calibration (baseline net_signal)"]
  end

  subgraph CTRL["2. Idle, Controls & Runner Calibration"]
    AMB_CAL --> IDLE["Idle (run_active = false, PC0 LED off)"]
    IDLE -->|"PE13 double press (< 500 ms)"| AMB_CAL
    IDLE -->|"PC13 user button"| TIME_CHK["Speak 24h HH:MM (0-59 PCM) & POST splittime"]
    IDLE -->|"PE13 single press"| PASS_CAL["1 s Runner-Profile Calibration (< 400 mm)"]
    PASS_CAL --> CAL_CHK{"Valid >= 10 samples & |delta| >= 0x0040?"}
    CAL_CHK -- "No (cancel run)" --> IDLE
    CAL_CHK -- "Yes (set pass_net_threshold)" --> CD["Play 321go.wav & Queue 'start' JSON"]
  end

  subgraph RUN["3. Gate Arming, Pass Detection & Voice"]
    CD --> ARM["Reset last_pass_tick; Wait 5 clear reads (>= 400 mm)"]
    ARM --> POLL["Poll VL53L1X every 5 ms (20 ms sensor cadence)"]
    POLL -->|"PE13 press"| STOP_EVT["Queue 'stop' JSON & Stop Run"]
    STOP_EVT --> IDLE
    POLL --> GATE_CHK{"Valid, >= 0.5 MCPS, < 400 mm, crosses threshold?"}
    GATE_CHK -- "No (clear >= 400 mm x5 -> re-arm)" --> POLL
    GATE_CHK -- "Yes (PG1 red LED on)" --> CONSEC{"2 consecutive reads within 200 mm?"}
    CONSEC -- "No" --> POLL
    CONSEC -- "Yes (score lap)" --> LAP["Compute elapsed_ms, Disarm, Update last_pass_tick"]
    LAP --> SPEAK_LAP["audio_speak_lap_time: 0-59 PCM -> PA4 DAC1 -> Speakers"]
    LAP --> QUEUE_LAP["Queue 'lap' JSON event (non-blocking)"]
    QUEUE_LAP --> POLL
  end

  subgraph CLOUD["4. Portable Field Network & Cloud Backend"]
    QUEUE_LAP --> POST_TASK["SplitPost FreeRTOS Task (LwIP HTTP POST)"]
    CD --> POST_TASK
    STOP_EVT --> POST_TASK
    POST_TASK --> RPI["Raspberry Pi Gateway (br0 192.168.168.138/24 NAT -> iPhone USB)"]
    RPI -->|"POST http://g-dc.be:83/sense/splitspeak"| NR["Node-RED Flow (HTTP 200)"]
    NR -->|"Format lap"| SLACK["Slack & Smartwatch Alert"]
    NR -->|"Collect session (start..stop)"| GSCRIPT["Google Apps Script"]
    GSCRIPT --> GSHEET["Google Sheets Per-Session Tab (Lap, Split, Cumulative, Clock Time)"]
  end
```

### Two-Stage Adaptive Calibration
Outdoor sunlight, track surfaces, and nearby walls all shift the VL53L1X sensor's ambient photon count. SplitSpeak calibrates against your exact venue before timing starts:

1. **Empty-gate ambient calibration (2 s):** Runs automatically on boot (`vl53l1_init()` configures short-distance mode, 20 ms timing budget, 20 ms inter-measurement period, and a lowered `0.5 MCPS` minimum return threshold to catch weaker leg returns). SplitSpeak collects 2 seconds of baseline `signal_rate - ambient_rate` readings (`net_signal`). Double-pressing `PE13` within 500 ms while idle (or right after stopping a run) repeats empty-gate calibration.
2. **Runner pass calibration (1 s):** When you single-press `PE13` to start a run, stand at your normal crossing distance (`< 40 cm`) for 1 second. SplitSpeak compares the runner's `net_signal` profile against the empty-gate baseline, sets a midpoint threshold (`pass_net_threshold`), and records whether a runner increases or decreases net return. If fewer than 10 valid near-range samples are captured or the two profiles are too similar (`|delta| < 0x0040`), the run is cancelled instead of arming a noisy detector.

### Countdown, Arming & False-Trigger Filtering
3. **Countdown & session start:** Once calibrated, SplitSpeak plays the `"3, 2, 1, go"` PCM clip (`AUDIO_CLIP_COUNTDOWN`), starts a new `run_session_id`, queues a `"start"` JSON event, and resets `last_pass_tick = xTaskGetTickCount()`.
4. **Arming:** The detector stays disarmed right after the countdown—and after every scored lap—until **5 consecutive readings** (`~100 ms`) report `distance_mm >= 400 mm`. You can stand right in front of the sensor during calibration and `"3, 2, 1, go"`, then run away cleanly without triggering a false Lap 1.
5. **Pass scoring:** The sensor task polls data-ready every 5 ms and scores a pass only when all of the following hold:
   - `range_status == 9` (`VL53L1_RANGE_STATUS_VALID`)
   - `signal_rate >= 0.5 MCPS` (`0x0040` in 9.7 format)
   - `distance_mm < 400 mm` (`RUN_PASS_THRESHOLD_MM`)
   - `net_signal` crosses `pass_net_threshold` in the calibrated direction
   - **2 consecutive matching readings** (`RUN_PASS_CANDIDATE_SAMPLES`) within **200 mm** of each other (`RUN_PASS_MAX_DISTANCE_DELTA_MM`)

   The red gate LED (`PG1`) lights while the calibrated gate condition is occupied, then clears as the split is scored and `pass_armed` resets.

### Button & LED Controls

| Control / LED | Pin | Behavior |
|---|---|---|
| **Run button** | `PE13` | **1× press (idle):** starts 1 s runner calibration → countdown → run<br>**1× press (running):** stops run and posts `"stop"` event<br>**2× press (< 500 ms):** repeats 2 s empty-gate ambient calibration |
| **Time check button** | `PC13` | Speaks current 24-hour time (`HH:MM`) and POSTs `splittime=YYYY-MM-DD HH:MM:SS` |
| **Run LED** | `PC0` | Blinks at 500 ms while a run is active |
| **Gate LED** | `PG1` | Active-low red LED; lights while a calibrated target occupies the gate |
| **Network LED** | `PA5` | Green status LED; on when SNTP time sync / internet connectivity is up |

---

## 2. Audio System (16 kHz PCM Voice)

Earlier prototypes used the 8 kHz Talkie LPC-10 speech synthesizer. The current firmware replaces Talkie completely with **63 mono 16 kHz, 8-bit unsigned PCM WAV clips** packed into [audio_samples.h](audio_samples.h) (`575,941` bytes in flash):

- **Numbers `0`–`59`** (`0.wav`–`59.wav`) for split times and 24-hour wall-clock announcements
- **Startup** (`startup.wav`) at boot
- **Connected** (`connected.wav`) on first SNTP/internet sync
- **Countdown** (`321go.wav`) before each run starts

Samples are streamed via `DAC1_OUT1` (`PA4`) timed by `DWT->CYCCNT` at 144 MHz, AC-coupled and low-pass filtered (`100 nF` + `10 kΩ` / `10 nF`, $f_c \approx 1.6\text{ kHz}$), and amplified by a **TDA1010A** stage driving two **Samsung 6 Ω** speakers.

<details>
<summary>Audio amplifier schematic &amp; low-pass filter</summary>

```
                   _____
  PA4 >-----||----|_____|-----+-----> TDA1010A pre-amp input
          100 nF   10 kΩ      |
                             === 10 nF
                              |
                             GND
```

<p align="center">
  <img src="documentation/audio%20amplifier/Audio%20amp%20schematic.png" alt="SplitSpeak TDA1010A audio amplifier schematic" width="760" />
</p>

</details>

---

## 3. Cloud Telemetry, Node-RED & Google Sheets

SplitSpeak queues events in an 8-slot FreeRTOS queue (`app_splitspeak.c`) so network latency never delays sensor polling. A dedicated worker task POSTs JSON payloads over plain HTTP to `g-dc.be:83/sense/splitspeak`:

```json
{
  "device": "splitspeak-01",
  "event": "lap",
  "session_id": 1,
  "lap_number": 3,
  "split_ms": 112357,
  "timestamp_valid": true,
  "timestamp": 1798366673000
}
```

- **`event` values:** `"start"` (after countdown), `"lap"` (on every crossing), and `"stop"` (when `PE13` ends the run).
- **Node-RED pipeline** ([documentation/Node-Red/SplitSpeak_flow.png](documentation/Node-Red/SplitSpeak_flow.png)): accepts `/sense/splitspeak`, replies `HTTP 200`, sends live formatted lap alerts to **Slack** (and smartwatch notifications), and buffers full sessions (`start` → `lap`s → `stop`) for Google Sheets.
- **Google Apps Script logger** ([documentation/Node-Red/Google%20sheet%20script.txt](documentation/Node-Red/Google%20sheet%20script.txt)): creates a dedicated worksheet tab per run (`yyyy-MM-dd HH.mm #<session_id>`) containing `Lap`, `Split` (`[m]:ss.000`), `Cumulative`, `Clock time`, and `Total`.

<p align="center">
  <img src="documentation/Node-Red/SplitSpeak_flow.png" alt="Node-RED SplitSpeak flow" width="720" />
</p>

<p align="center">
  <img src="documentation/Googlesheet%20logging.png" alt="Logged 12-lap 400m session in Google Sheets" width="820" />
</p>

Real track data from a 12 × 400 m (4.8 km) session (`22:40.948` total) logged by SplitSpeak and analyzed in [SplitSpeak - Event Analysis.pdf](documentation/SplitSpeak%20-%20Event%20Analysis.pdf).

---

## 4. Hardware Architecture & Portable Field Setup

<p align="center">
  <img src="documentation/hardware%20overview.jpg" alt="Internal hardware overview" width="780" />
</p>

### Microcontroller Pinout (`STM32C5A3ZGT6` / `NUCLEO-C5A3ZG`)

| Signal | Pin | Function |
|---|---|---|
| `VL53L1X SCL` | `PB6` | `I2C1` @ 100 kHz (with automatic 9-clock bus recovery on boot) |
| `VL53L1X SDA` | `PB7` | `I2C1` data |
| `VL53L1X XSHUT` | `PB5` | Sensor hardware reset / boot control |
| `VL53L1X GPIO1` | `PH1` | Sensor interrupt pin (data-ready is polled via I2C) |
| `Audio Out` | `PA4` | `DAC1_OUT1` → 1.6 kHz RC filter → TDA1010A amp → dual 6 Ω speakers |
| `Gate LED` | `PG1` | Active-low red LED (`LD2`) |
| `Run LED` | `PC0` | Blinks while a run is active |
| `Status LED` | `PA5` | Green LED; lit when SNTP time sync is active |
| `Run Start / Stop / Cal` | `PE13` | Single press: start/stop run; double press (< 500 ms): ambient calibration |
| `Time Check` | `PC13` | User button: speaks current time and POSTs `splittime` |

### Power & Field Networking
- **3S Battery Charger & BMS** ([documentation/charger/Charger schematicV2.png](documentation/charger/Charger%20schematicV2.png)): Current-limited charging (`Q2`), TL431 over-voltage cutoff (`U3`/`Q1`), per-cell TL431 + TIP32C shunt balancing, 3 A fuse (`F1`), charge-full LED (`U1`), and under-voltage load disconnect (`U2`/`Q7`).
- **Portable Track Internet** ([documentation/Network configuration.pdf](documentation/Network%20configuration.pdf)): An internal **Raspberry Pi** bridges `eth0` and `wlan0` (`br0` at `192.168.168.138/24`, DHCP `192.168.168.200–240`, SSID `WifiAccesspoint`) and NATs traffic to an **iPhone USB-tethered** WAN (`172.20.10.x`). The Nucleo acquires an address via DHCP (with static fallback `192.168.168.100` in [app_config.h](app_config.h)) and syncs its RTC via SNTP (`pool.ntp.org`, `APP_CET_OFFSET_SECONDS = 3600`).

<details>
<summary>3S Charger / BMS schematic &amp; front enclosure view</summary>

<p align="center">
  <img src="documentation/charger/Charger%20schematicV2.png" alt="SplitSpeak 3S charger and BMS schematic" width="820" />
</p>

<p align="center">
  <img src="documentation/Project%20image.jpeg" alt="SplitSpeak front enclosure powered on" width="760" />
</p>

</details>

---

## 5. Repository Layout

| Path | Description |
|---|---|
| [main.c](main.c) / [main.h](main.h) | FreeRTOS tasks (`tof_sensor_task`, `run_button_task`, `internet_connected_task`), VL53L1X driver & calibration, pass detector, and DAC PCM playback |
| [audio_samples.h](audio_samples.h) | Unified 16 kHz 8-bit PCM sample table (63 clips: `0`–`59`, `startup`, `connected`, `321go`) |
| [audio/samples](audio/samples) | Source WAV files and Audacity projects used to generate `audio_samples.h` |
| [app_splitspeak.c](app_splitspeak.c) / [app_splitspeak.h](app_splitspeak.h) | FreeRTOS event queue and HTTP JSON telemetry client (`start`, `lap`, `stop`, `splittime`) |
| [app_sntp_client.c](app_sntp_client.c) / [app_lwip.c](app_lwip.c) / [app_config.h](app_config.h) | LwIP Ethernet stack, DHCP + static fallback, mDNS (`SplitSpeak`), and SNTP RTC synchronization |
| [documentation](documentation) | Hardware photos, KiCad/Multisim schematics (audio amp, 3S BMS/charger), panel artwork, [end-to-end Mermaid flow](documentation/splitspeak-flow.md), Node-RED flow, Google Apps Script, network setup, and race analysis |
| [CMakeLists.txt](CMakeLists.txt) / [CMakePresets.json](CMakePresets.json) | STM32Cube CMake + Ninja build configuration (`debug_GCC_NUCLEO-C5A3ZG` / `release_GCC_NUCLEO-C5A3ZG`) |

---

## 6. Building & Flashing

The project uses CMake + Ninja with the STM32Cube GCC toolchain (`arm-none-eabi-gcc 14.3.1`):

```bash
# Configure and build the Debug image
cube-cmake --preset debug_GCC_NUCLEO-C5A3ZG
cube-cmake --build build/debug_GCC_NUCLEO-C5A3ZG

# Or build the Release image
cube-cmake --preset release_GCC_NUCLEO-C5A3ZG
cube-cmake --build build/release_GCC_NUCLEO-C5A3ZG
```

Flash and debug `build/debug_GCC_NUCLEO-C5A3ZG/splitspeak.elf` via the **`SplitSpeak: Debug STM32C5A3ZG`** launch configuration in [.vscode/launch.json](.vscode/launch.json) (SWD via ST-LINK), or program directly with STM32CubeProgrammer.

---

## 7. License

Firmware sources are licensed under the terms in [LICENSE](LICENSE) in the repository root.
