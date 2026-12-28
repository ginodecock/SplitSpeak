# SplitSpeak End-to-End Solution Flow

```mermaid
flowchart TD
  subgraph BOOT["1. Boot & Initialization (main / app_init)"]
    PWR["Power On (NUCLEO-C5A3ZG)"] --> SYS["mx_system_init then app_init:<br/>logger, LwIP, SNTP client,<br/>app_splitspeak_start (event queue + SplitPost & AppSplitSpeak tasks)"]
    SYS -->|fail| ERR["error_handler: status LED blink forever"]
    SYS --> SPK_BOOT["audio_speak_startup: startup clip -> DAC1 PA4 -> TDA1010A speakers"]
    SPK_BOOT --> TASKS["main creates FreeRTOS tasks:<br/>ToFSensor (prio 2), RunButton PE13 (prio 3),<br/>InternetConnected (prio 1) -> vTaskStartScheduler"]
    TASKS --> TOF_INIT["tof_sensor_task: vl53l1_init<br/>I2C1 100 kHz, XSHUT PB5, model 0xEACC,<br/>short mode, 20 ms budget, >= 0.5 MCPS"]
    TOF_INIT -->|fail| TOF_ERR["status LED on, deinit, task deleted"]
    TOF_INIT --> AMB_CAL["2 s empty-gate ambient calibration<br/>(baseline net_signal = signal - ambient)"]
  end

  subgraph CTRL["2. Idle, Controls & Runner Calibration"]
    AMB_CAL -->|fail / < 10 samples| DISABLED["run start disabled: deinit + task deleted"]
    AMB_CAL -->|ok| IDLE["Idle (run_active = false, PC0 LED off)"]
    NET_TASK["internet_connected_task: SNTP check every 100 ms<br/>PA5 status LED + connected clip on first connect"] -.-> IDLE

    IDLE -->|"PE13 double press (< 500 ms)"| AMB_CAL
    IDLE -->|"PC13 user button (AppSplitSpeak task)"| TIME_CHK["Speak 24h HH:MM (0-59 PCM clips)<br/>HTTP POST splittime=<time>"]
    IDLE -->|"PE13 single press, then 500 ms elapsed,<br/>calibrated and no calibration active"| START_RUN["run_active = true, PC0 blinks 500 ms"]
    START_RUN --> PASS_CAL["1 s runner-profile calibration (< 400 mm,<br/>>= 10 samples)"]
    PASS_CAL --> CAL_CHK{"Profiles valid &<br/>|pass_net - ambient_net| >= 0x0040?"}
    CAL_CHK -- "No (cancel run)" --> IDLE
    CAL_CHK -- "Yes" --> THRESH["threshold = ambient_net + delta/2<br/>direction = higher or lower"]
    THRESH --> CD["Play 321go countdown clip"]
    CD --> SESSION["new session_id, lap_number = 0<br/>Queue 'start' event JSON"]
  end

  subgraph RUN["3. Gate Arming, Pass Detection & Voice"]
    SESSION --> ARM["last_pass_tick = now; disarm detector<br/>wait 5 clear reads (>= 400 mm) to arm"]
    ARM --> POLL["Poll VL53L1X data-ready every 5 ms<br/>(20 ms sensor cadence)"]
    POLL -->|"PE13 press while running"| STOP_EVT["run_active = false, PC0 off<br/>Queue 'stop' event JSON"]
    STOP_EVT --> IDLE
    POLL --> GATE_CHK{"Valid, >= 0.5 MCPS, < 400 mm,<br/>net signal crosses threshold?"}
    GATE_CHK -- "Yes" --> LED_ON["PG1 red LED on"]
    GATE_CHK -- "No, >= 400 mm x5" --> ARM
    GATE_CHK -- "No" --> LED_OFF["PG1 red LED off"] --> POLL
    LED_ON --> CONSEC{"2 consecutive occupied reads<br/>within 200 mm?"}
    CONSEC -- "No" --> POLL
    CONSEC -- "Yes (score lap)" --> LAP["elapsed_ms = now - last_pass_tick<br/>lap_number++, disarm, red LED off"]
    LAP --> QUEUE_LAP["Queue 'lap' event JSON<br/>(session_id, lap_number, split_ms)"]
    QUEUE_LAP --> SPEAK_LAP["audio_speak_lap_time: 0-59 PCM clips<br/>-> DAC1 PA4 -> speakers"]
    SPEAK_LAP --> POLL
  end

  subgraph CLOUD["4. Portable Field Network & Cloud Backend"]
    QUEUE_LAP --> POST_TASK["SplitPost task (non-blocking queue consumer)"]
    SESSION --> POST_TASK
    STOP_EVT --> POST_TASK
    TIME_CHK --> POST_TASK
    POST_TASK --> DNS["DNS resolve g-dc.be (once, cached)"]
    DNS --> RPI["Raspberry Pi Gateway (br0 192.168.168.138/24 NAT -> iPhone USB)"]
    RPI -->|"HTTP POST :83 /sense/splitspeak<br/>{device: splitspeak-01, event, session_id,<br/>lap_number, split_ms, timestamp_valid, timestamp}"| NR["Node-RED Flow (HTTP 200)"]
    NR -->|"Format lap"| SLACK["Slack & Smartwatch Alert"]
    NR -->|"Collect session (start..stop)"| GSCRIPT["Google Apps Script"]
    GSCRIPT --> GSHEET["Google Sheets Per-Session Tab (Lap, Split, Cumulative, Clock Time)"]
  end
```

## Firmware event protocol

Events are queued by `app_splitspeak_post_event()` (non-blocking, 8-entry queue) and
POSTed by the `SplitPost` task as JSON so a slow network never blocks lap detection:

```json
{"device":"splitspeak-01","event":"start|lap|stop","session_id":1,"lap_number":0,"split_ms":0,"timestamp_valid":true,"timestamp":1767000000000}
```

- `start`: queued after the countdown, with a new `session_id`.
- `lap`: queued per detected pass with `lap_number` and `split_ms`.
- `stop`: queued when PE13 stops a run that had started.
- `timestamp` is Unix time in milliseconds, present only when SNTP reports internet connectivity.
- The PC13 button uses a separate plain-text POST body: `splittime=<HH:MM:SS>`.
