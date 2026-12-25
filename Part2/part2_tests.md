# Part 2.3 Normal test and stress test

## 1. What changes and what stays fixed

We change **one workload parameter**: the computation per LevelSensor job, `SENSOR_COMPUTE_MS`.

| Setting (in `sketch.ino`) | Normal test | Stress test | Why |
|---|---|---|---|
| `SENSOR_COMPUTE_MS` | **1** | **17** | The only change. It raises the CPU demand of the P3 task from about 1.14 ms to about 17.14 ms per 20 ms period. Total utilisation goes from 22.8 % to 102.8 % (see [prediction.md](prediction.md) §4 and §6). |
| `TELEMETRY_COMPUTE_MS` | 2 | 2 | fixed |
| `ANALYTICS_COMPUTE_MS` | 30 | 30 | fixed |
| Periods: Sensor / Telemetry / Analytics | 20 / 100 / 200 ms | same | fixed |
| Deadlines: Sensor / Telemetry / Analytics | 20 / 100 / 200 ms (= period) | same | fixed before testing (Part 1.1) |
| Pump-off deadline (level sample → GPIO6 LOW) | 50 ms | same | fixed before testing (Part 1.1) |
| Priorities: PumpCtrl / Link / Sensor / Telemetry / Analytics | 5 / 4 / 3 / 2 / 1 | same | fixed |
| `LINK_TX_MS` | 10 ms | same | fixed |
| `RUN_DURATION_MS` | 30 000 ms | same | measurement window: jobs and messages released in [0, 30 000) ms |
| `SETTLE_MS` | 250 ms | same | wait time after the window. It is longer than the largest deadline (200 ms), so every measured job's deadline has passed before results are printed. |
| `SCRIPTED_LEVEL`, `LEVEL_START`, `LEVEL_STEP` | 1, 2000, 50 | same | The level is scripted, not read from the slider, so both runs get the same input. It rises 50 per sample while the pump GPIO is ON and falls 50 while it is OFF. |
| `DISABLE_IDLE_WDT` | 1 | same | IDLE never runs in the stress test. Without this, the task watchdog would print from an interrupt during the run. |
| `MEASURE_C_AT_START` | 1 | same | prints the C of each job before the tasks start |
| Board / simulator | Wokwi ESP32-C3 DevKitM-1, default settings, tick = 1000 Hz | same | fixed |

## 2. How to repeat both tests

1. Open the Wokwi project: <https://wokwi.com/projects/483037417037524993>. Paste in `sketch.ino` and `diagram.json` from the submitted commit.
2. **Normal test.** Check that `SENSOR_COMPUTE_MS` is `1`, then press Start.
3. Wait for `=== END ===`. It appears after about 30.25 s of simulated time plus the print time.
4. Copy the whole Serial Monitor output into `logs/part2_normal.txt`.
5. **Stress test.** Change only `SENSOR_COMPUTE_MS` to `17`, then run again.
6. Save the output as `logs/part2_stress.txt`.
7. Check both logs independently of the board's own SUMMARY lines:

   ```
   python tools/check_part2_log.py logs/part2_normal.txt logs/part2_stress.txt
   ```

The first data line of each log, `SETTINGS,...`, records every input above. Check that it differs between the two logs only in `SENSOR_COMPUTE_MS`.

## 3. How the timing is measured

* **Clock.** All timestamps come from `esp_timer_get_time()`, a single µs board clock shared by all tasks.
* **t = 0.** The Logger task (highest priority, blocked for the rest of the run) reads `t0` on the tick of the common first release. All times are printed in ms relative to `t0`.
* **Tick conversion.** `configTICK_RATE_HZ = 1000` (printed by the sketch), so 1 tick = 1 ms. Periods use `vTaskDelayUntil` in ticks. A release time in ms is therefore job ID × period in ms.
* **Job ID.** Each periodic task numbers its jobs k = 0, 1, 2, …. Job k is released at k·T.
* **Message ID.** Each message carries a unique ID. Its release is the sender's event time (the level sample for pump commands).

| Record | release | start | finish |
|---|---|---|---|
| `JOB` (Sensor, Telemetry, Analytics) | k·T | first instruction of the job | after the job's last step (sending its message, if any) |
| `LINK` | sender event time | Link takes the message from `linkQueue` | end of the 10 ms transmission |
| `MSG` (PumpCtrl) | sender event time | PumpCtrl takes the message | GPIO written (the required action) |
| `UNFINISHED` | k·T | – | not finished when the results are printed. Its deadline has already passed, so it counts as a miss. |

* start delay = start − release
* response time = finish − release
* `met` = 1 if response ≤ deadline, otherwise 0
* misses = late + unfinished

Records are stored in RAM (about 20 bytes each). Each write is protected by a short critical section, because several tasks write to the same buffer. The records are printed only after the application tasks are suspended, so Serial output cannot change the measured times. `RECORDS,stored=…,dropped=…` must show `dropped=0`.

## 4. Expected outcome (from [prediction.md](prediction.md), written before testing)

| Job | Normal: max response | Normal: misses | Stress: max response | Stress: misses |
|---|---|---|---|---|
| Sensor (D = 20 ms) | ≈ 1.2 ms | 0 / 1500 | ≈ 17.2–17.7 ms | 0 / 1500 |
| Telemetry (D = 100 ms) | ≈ 3.3 ms | 0 / 300 | ≈ 19.3 ms | 0 / 300 |
| Analytics (D = 200 ms) | ≈ 34.6 ms | 0 / 150 | first job ≈ 259 ms, rising to ≈ 6 s | **150 / 150** (about 120 completed, the rest unfinished) |
| Pump-off (D = 50 ms) | ≈ 11.0 ms | 0 / 22 | ≈ 27 ms | 0 / 21 |
| Scripted level max / min | 3700 / 2000 | – | 3750 / 1950 (one step of overshoot and undershoot) | – |

A quick fixed-priority simulation with the measured C values gives the same picture: Sensor at 17.14 ms, Telemetry at 19.36 ms and Analytics job 0 at 259.5 ms, and every Analytics job misses.

## 5. Results

Run on 21 Dec 2026 in Wokwi (ESP32-C3 DevKitM-1), from the current `sketch.ino`. Raw logs: [`logs/part2_normal.txt`](../logs/part2_normal.txt) and [`logs/part2_stress.txt`](../logs/part2_stress.txt). Every number below was re-checked from the raw trace rows with `tools/check_part2_log.py`, and the check agrees with the board's `SUMMARY` lines. Both logs show `RECORDS ... dropped=0` and no `task_wdt` warnings. The two `SETTINGS` lines differ only in `SENSOR_COMPUTE_MS`.

* Run by: Zec Vone

| Job | Workload | Jobs observed (released / completed) | Max response time (ms) | Max start delay (ms) | Deadline misses (late + unfinished) |
|---|---|---|---|---|---|
| Sensor (D = 20) | normal | 1500 / 1500 | 1.356 | 0.047 | 0 |
| Telemetry (D = 100) | normal | 300 / 300 | 3.455 | 1.294 | 0 |
| Analytics (D = 200) | normal | 150 / 150 | 35.160 | 3.511 | 0 |
| Pump-off (D = 50) | normal | 22 / 22 | 11.073 | – | 0 |
| Sensor (D = 20) | stress | 1500 / 1500 | 17.571 | 0.047 | 0 |
| Telemetry (D = 100) | stress | 300 / 300 | 19.644 | 17.414 | 0 |
| Analytics (D = 200) | stress | 150 / 115 | 7358.495 | 7097.493 | **150** (115 late + 35 unfinished) |
| Pump-off (D = 50) | stress | 21 / 21 | 27.073 | – | 0 |

| Other measurements | Normal | Stress |
|---|---|---|
| Scripted level max / min | 3700 / 2000 | **3750 / 1950** |
| Pump-on messages (no deadline): count, max response | 22, 11.073 ms | 20, 27.073 ms |
| STATUS messages (no deadline): count, max end-to-end | 300, 17.768 ms | 300, 17.778 ms |
| Measured C of Sensor (avg / max) | 1.145 / 1.482 ms | 17.138 / 17.475 ms |

## 6. Comparison with the prediction and interpretation (Part 2.5)

| Item | Predicted | Measured | Match? |
|---|---|---|---|
| Normal: misses, all tasks | 0 | 0 | yes |
| Normal: Analytics max response | ≈ 34.6 ms | 35.16 ms | yes (+0.6 ms) |
| Normal: pump-off events / max response | 22 / ≈ 11.0 ms | 22 / 11.07 ms | yes |
| Stress: Sensor max response, misses | ≈ 17.2–17.7 ms, 0 | 17.57 ms, 0 | yes |
| Stress: Telemetry max response, misses | ≈ 19.3 ms, 0 | 19.64 ms, 0 | yes |
| Stress: pump-off response / events | ≈ 27 ms / 21 | 27.07 ms / 21 | yes |
| Stress: level overshoot | 3750 / 1950 | 3750 / 1950 | yes |
| Stress: Analytics misses | 150 / 150 | 150 / 150 | yes |
| Stress: Analytics job 0 response | ≈ 259 ms | 278.3 ms | later than predicted |
| Stress: Analytics completed / max response | ≈ 120 / ≈ 6 s | 115 / 7.36 s | worse than predicted |

**Fixed priority protected the safety path.** At 102.8 % utilisation, every Sensor, Telemetry and pump-off job still met its deadline. All of the overload went to Analytics, the lowest-priority task, which missed all 150 jobs. Telemetry's maximum start delay rose from 1.3 to 17.4 ms because it now waits for each 17 ms Sensor job, but it still finishes well within 100 ms.

**The Analytics backlog grows without limit.** The response time rises steadily through the stress trace:

```
JOB,Analytics,0,  release 0.000,     start 19.504,    finish 278.298,   resp 278.298
JOB,Analytics,1,  release 200.000,   start 278.348,   finish 539.430,   resp 339.430
JOB,Analytics,2,  release 400.000,   start 539.480,   finish 798.384,   resp 398.384
JOB,Analytics,114,release 22800.000, start 29897.493, finish 30158.495, resp 7358.495
UNFINISHED,Analytics,115 ... 149 (35 jobs, deadline already passed)
```

Each job needs 30 ms of CPU, but Analytics only gets about 30 ms every 260 ms (about 11.5 % of the CPU). Jobs are released every 200 ms, so each response is about 60 ms longer than the one before. The system cannot recover while the overload lasts.

**Why Analytics did worse than predicted.**

1. *Job 0: 278 ms instead of 259 ms.* The prediction had job 0 finishing at 259.4 ms, just before the Sensor release at 260 ms. The prediction left some overhead out:
   * Sensor jobs averaged 17.176 ms in the trace, against the 17.14 ms used in the prediction.
   * The 1 ms tick interrupt, context switches and the Link/PumpCtrl work also use CPU.

   That overhead pushed job 0 past 260 ms, so one more 17 ms Sensor job preempted it and it finished at about 278 ms. Close to a release boundary, a small error in C moves the response time by a whole higher-priority job.
2. *115 completed and 7.4 s maximum, instead of about 120 and about 6 s.* Analytics actually got about 11.5 % of the CPU instead of the predicted 12.1 %. Under overload that 0.6 % shortfall builds up over every frame, so the backlog, and therefore the response time, grows faster than predicted.

The normal test agrees with the prediction to within about 0.6 ms. That gap has the same cause, overhead the prediction did not include, but with 77 % of the CPU idle it has no effect on any deadline.

**A deadline that is met is not the whole story.** Pump-off met its 50 ms deadline in both tests (11.1 ms normal, 27.1 ms stress). In the stress test, however, it completes after the next level sample at +20 ms. That sample still sees the pump ON, so the level overshoots to 3750 instead of stopping at 3700 (and undershoots to 1950 on the way down). With a 50 ms budget, the system stays safe in this simulation, but the margin to overflow is smaller.

**What this shows under our settings.** In Wokwi with a 1 kHz tick and these C values, the task set is schedulable with large slack in the normal workload (22.8 % utilisation). Increasing only the Sensor computation from 1 to 17 ms per job overloads the CPU. Fixed-priority preemptive scheduling then keeps the high-priority, safety-critical jobs on time and makes the lowest-priority task fail, which is the intended design choice.

The old trace `logs/part2_normal_run1` came from an earlier logging version and is kept as the Part 2.2 preemption evidence. Part 2.3 uses only the two logs above, which come from the same sketch.
