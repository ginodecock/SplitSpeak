# SplitSpeak

A talking run-timing gate for a run / interval workout, built on an STM32 
NUCLEO-C5A3ZG board with FreeRTOS, LwIP and a VL53L1X Time-of-Flight laser 
distance sensor.

Place the sensor at the finish line. SplitSpeak watches the line, calls out 
every split with a built-in robotic voice, and uploads the split to 
[g-dc.be](https://g-dc.be) over Wi-Fi/Ethernet (plain HTTP).

---

## 1. The principle: how SplitSpeak tracks your run

```
             sensor gate at the finish line
             |
             |    1. runner approaches:    distance > 40 cm
             |       the gate is "armed" for a pass
             v
       ~~~ ~~~ ~~~
             |
             |    2. runner crosses:       distance <= 40 cm
             |       red LED lights up while inside the gate
             v
             (pass edge scores a split)
```

1. **Calibrate the empty gate.** At boot, the sensor initializes and records
   two seconds of ambient readings while the gate is empty. Serial output
   reports sample counts and average/minimum/maximum signal-minus-ambient
   readings, along with average signal, ambient, and valid distance. Double
   pressing PE13 while idle repeats this calibration to update the baseline.
2. **Calibrate the runner.** Press PE13 while standing at the normal crossing
   distance, then hold position for one second. SplitSpeak prints the runner
   calibration readings and compares that profile with the empty-gate profile.
   If too few valid near-range samples were collected or the profiles are too
   similar, the run is cancelled rather than starting with an unreliable
   detector.
3. **Start and arm.** The voice countdown plays after runner calibration. The
   gate stays disarmed after the countdown until five readings show that the
   runner has cleared beyond 40 cm. It then detects the next entry.
4. **Detect the pass.** A valid range below 40 cm must match the calibrated
   signal-minus-ambient profile and be present in two consecutive readings
   within 20 cm of each other. The red LED lights while a reading matches the
   calibrated runner profile. After scoring, the gate stays disarmed until
   five readings show that it has cleared beyond 40 cm, so a runner lingering
   in the gate scores only once.
5. **Time the interval.** The split is the elapsed time since the previous
   pass (or since the 3-2-1 countdown at the start of the run), measured with
   the FreeRTOS tick counter.
6. **Speak the split.** Each split is spoken aloud through the DAC with the
   built-in Talkie LPC-10 speech synthesizer, using clock vocabulary:
   "oh five", "thirteen", "one twenty five".
7. **Upload the split.** In parallel, the split is queued and POSTed to
   `g-dc.be` as `split=<min>:<sec>` (e.g. `split=1:25`), so a slow network
   never blocks the lap detection.

### Run control

- **PE13 button:** while idle, a single press starts the run after a 500 ms
  double-press window; a second press within that window calibrates ambient
  with the gate empty and leaves the device idle. During a run, a press stops
  it; a second press within 500 ms then starts ambient calibration. The PC0
  LED blinks while the run is active.
- Runner calibration happens after a single-press start and before the voice
  countdown - "3", "2", "1", "START" - so the runner can be in position during
  calibration and clear the gate after "START".
- **PC13 user button** speaks the current time-of-day ("Good morning. The time 
  is eleven thirty six A M") and also POSTs it as `splittime=YYYY-MM-DD HH:MM:SS`.

### Speech output

All audio comes from the Talkie LPC-10 speech engine rendered on DAC1 OUT1 
(PA4) at 8 kHz, no external speaker driver needed:

| Event                | Spoken                                              |
|----------------------|-----------------------------------------------------|
| Boot                 | "START UP"                                          |
| Internet connected   | "CONNECTED"                                         |
| Run start            | "3" ... "2" ... "1" ... "START"                     |
| Each split           | split time in clock words ("one twenty five")       |
| Time check (PC13)    | "Good evening. The time is nine fifteen P M"        |

The whole-word hours (ONE..TWELVE), teens, tens, "OH", "O'CLOCK" and A.M./P.M. 
frames come from the Talkie "Vocab_US_Clock" vocabulary (see 
`talkie_clock_vocab.h`).

## 2. Hardware setup

| Signal            | Pin  | Notes                                             |
|-------------------|------|---------------------------------------------------|
| VL53L1X I2C SCL   | PB6  | I2C1 @ 100 kHz                                    |
| VL53L1X I2C SDA   | PB7  |                                                   |
| VL53L1X XSHUT     | PB5  | sensor reset; sensor initializes and calibrates at boot |
| VL53L1X GPIO1     | PH1  | data-ready interrupt (data-ready is also polled)  |
| Speaker (DAC1_OUT1)| PA4 | amplified speaker for Talkie speech               |
| Red distance LED  | PG1  | active-low; on while a runner is inside the gate  |
| Run LED           | PC0  | blinks while the run is active                    |
| Green status LED  | PA5  | STLINK status LED; on when SNTP sync is up         |
| Run start/stop    | PE13 | press to start the run, press again to stop it    |
| User button       | PC13 | speaks and posts the current time                 |

Gate distance threshold: 40 cm (`RUN_PASS_THRESHOLD_MM` in `main.c`). Ambient
and runner calibration durations and the minimum profile separation are
defined in `main.c`.

## 3. Network

The firmware is based on the ST *lwip_sntp_client_freertos* example:

- DHCP acquires the IP address (static fallback after a timeout; see 
  `app_config.h`), mDNS announces the hostname.
- An SNTP client periodically syncs the RTC so the time announcements and the 
  POSTed timestamps are correct.
- HTTP POSTs to `g-dc.be` (port 83):
  - every pass: `split=<min>:<sec>`
  - user button: `splittime=YYYY-MM-DD HH:MM:SS`

## 4. Project layout

| File                   | Purpose                                              |
|------------------------|------------------------------------------------------|
| `main.c`               | run logic, VL53L1X driver, Talkie LPC-10 speech, split detection and speaking |
| `talkie_clock_vocab.h` | Talkie US clock word frames used for fluent speech   |
| `app_splitspeak.c`     | queues splits, POSTs them over HTTP                  |
| `app_sntp_client.c`    | SNTP time sync into the RTC                          |
| `app_lwip.c`           | network stack, DHCP, mDNS                            |

## 5. License

Firmware sources are licensed per the LICENSE file in the repository root. 
The speech data in `talkie_clock_vocab.h` comes from the [Talkie 
library](https://github.com/going-digital/Talkie) (Vocab_US_Clock), 
Copyright 2011 Peter Knight, GPLv2.
