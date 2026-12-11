# Part 1.4 Scheduling Prediction

## 1. Inputs

C values come from Part 2's log, [`logs/c_measurement.txt`](../logs/c_measurement.txt). The sketch's `MEASURE_C_AT_START` helper runs each job body 20 times on its own in `setup()`, before the scheduler starts the tasks, and times it with `esp_timer_get_time()`. An independent run by Part 1 gave the same values to within 0.001 ms.

| Task | Priority | Period / trigger | Deadline | C estimate (burnCPU) | C measured max | C measured avg |
|---|---|---|---|---|---|---|
| PumpCtrl | 5 | message in pumpQueue | 50 ms (pump-off, from the sample) | 0.2 ms | 0.020 ms | 0.019 ms |
| Link | 4 | message in linkQueue | covered by the end-to-end deadline | 0.1 ms + 10 ms blocked | 0.082 ms + 10 ms blocked | 0.049 ms |
| LevelSensor | 3 | periodic 20 ms | 20 ms | 1 ms | 1.516 ms | 1.137 ms |
| Telemetry | 2 | periodic 100 ms | 100 ms | 2 ms | 2.174 ms | 2.145 ms |
| Analytics | 1 | periodic 200 ms | 200 ms | 30 ms | 29.995 ms | 29.994 ms |

The expected timeline below uses the **average** C. The **maximum** C gives the upper bound. The LevelSensor maximum (1.516 ms) is far above its average (1.137 ms). That fits a one-off slow first ADC read, so it is not used for the expected values.

## 2. The case

* **Workload:** normal test (`SENSOR_COMPUTE_MS = 1`).
* **Release:** LevelSensor, Telemetry and Analytics are all released together at t = 0. This synchronous release is the critical instant for the lowest-priority task.
* **Selected job:** Analytics job 0 (P1, C ≈ 30 ms, D = 200 ms).
* **Competing tasks:** LevelSensor (P3), Telemetry (P2), and the Link (P4) and PumpCtrl (P5) pair that handles Telemetry's STATUS message.

## 3. Predicted execution order

| Step | Time, burnCPU estimates (ms) | Time, measured C (ms) | Running | Event |
|---|---|---|---|---|
| 1 | 0 – 1.0 | 0 – 1.14 | LevelSensor job 0 (P3) | All three periodic tasks are released. LevelSensor is the highest-priority ready task. The level reads 2000 and `pumpOn` starts true, so no message is sent. |
| 2 | 1.0 – 3.0 | 1.14 – 3.28 | Telemetry job 0 (P2) | Sends STATUS at the end of the job. Link (P4) preempts Telemetry for about 0.03 ms to take the message, then calls `vTaskDelay(10)` in tick 3 and blocks until tick 13. |
| 3 | 3.05 – 13.0 | 3.31 – 13.00 | Analytics job 0 (P1) | Starts its 30 ms job. 9.7 ms done. |
| 4 | 13.0 – 13.25 | 13.00 – 13.04 | Link, then PumpCtrl (P5) | **Preemption 1.** Link wakes on tick 13 and forwards STATUS. PumpCtrl preempts Link at once and records the completion. Analytics is unfinished and ready. |
| 5 | 13.25 – 20.0 | 13.04 – 20.00 | Analytics | 16.7 ms done. |
| 6 | 20.0 – 21.0 | 20.00 – 21.14 | LevelSensor job 1 (P3) | **Preemption 2.** Sensor job 1 is released while Analytics is unfinished. |
| 7 | 21.0 – 34.3 | 21.14 – 34.48 | Analytics | **Finishes.** R ≈ 34.5 ms ≤ 200 ms, so the job **meets** its deadline. |

**Prediction:** Analytics job 0 finishes at about **34.5 ms**, with a response time of 34.5 ms against a deadline of 200 ms. It **meets** the deadline with about 165 ms of slack.

* **Range:** 34.3 ms with the burnCPU estimates (this matches the group draft), up to 35.3 ms with the measured maxima.
* **Preemption:** Analytics is preempted twice. Link and then PumpCtrl preempt it at 13.0 ms, and LevelSensor job 1 preempts it at 20.0 ms. Telemetry is also preempted briefly by Link at 3.28 ms, because its `xQueueSend` wakes a higher-priority task.
* **Blocking:** none of the measured jobs waits on a shared resource.
  * The sketch has no mutex or semaphore.
  * Both senders call `xQueueSend(..., 0)` into a 16-slot queue, so they never wait.
  * Link blocks itself during the 10-tick transmission. That self-blocking is what lets Analytics run from 3.3 to 13.0 ms.
* **Priority inversion:** it cannot happen without shared locks.

## 4. Analytical cross-check: response-time analysis

The response time of Analytics is found by iterating

R = C_A + Σ ⌈R / T_j⌉ · C_j

over the higher-priority tasks. Link and PumpCtrl count as one sporadic job per STATUS message, released every 100 ms with Telemetry.

| C values | Iteration | R (ms) |
|---|---|---|
| burnCPU estimates | 30 → 30 + 2·1 + 1·2 + 0.3 = 34.3 → 34.3 (converged) | **34.3** |
| measured avg | 29.99 → 29.99 + 2·1.14 + 1·(2.15 + 0.07) = 34.5 (converged) | **34.5** |
| measured max | 30.0 → 30.0 + 2·1.52 + 1·(2.17 + 0.10) = 35.3 (converged) | **35.3** |

* **Utilisation, normal test:** 1.14/20 + 2.15/100 + 30/200 = 0.228 (22.8 %). This is below the Liu & Layland bound of 3(2^(1/3) − 1) = 0.780 for three periodic tasks, so the set is schedulable with these rate-monotonic priorities.
* **Model check:** a small fixed-priority scheduling model, [`analysis/sched_model.py`](../analysis/sched_model.py), reproduces this table: 34.3 ms with the estimates and 34.48 ms with the measured averages.

## 5. Further predictions for the 30 s normal test (for Part 2 to compare)

| Job | Jobs in 30 s | Predicted max response | Deadline | Predicted misses |
|---|---|---|---|---|
| LevelSensor | 1500 | ≈ 1.2 ms | 20 ms | 0 |
| Telemetry | 300 | ≈ 3.3 ms | 100 ms | 0 |
| Analytics | 150 | ≈ 34.6 ms | 200 ms | 0 |
| Pump-off (sample → GPIO6 LOW) | 22 | ≈ 11.0 ms | 50 ms | 0 |
| STATUS end-to-end | 300 | ≤ ≈ 17.7 ms (when it queues behind an alarm) | none | n/a |

**Pump-off chain:**

1. LevelSensor job: 1.14 ms.
2. The URGENT message is sent, and Link takes it immediately.
3. `vTaskDelay(10)` is called in tick 1 and returns on tick 11.
4. Link forwards the message, and PumpCtrl sets GPIO6 LOW at about **11.0 ms** after the sample.

**Pump-off bounds:**

* If the transmission lasts a full 10 ms and the maximum C values apply, the response is at most 1.52 + 10 + 0.10 = 11.6 ms.
* If a STATUS message has just started transmitting, the alarm also waits for that message (up to 10 ms plus 0.10 ms of CPU), giving at most **21.7 ms**.
* Both bounds meet the 50 ms deadline.

With synchronous release, that busy-link case does not occur in the scripted run. Alarms are sent at 1.1, 21.1, 41.1, 61.1 and 81.1 ms within each 100 ms frame, and STATUS occupies the link only from 3.3 to 13.0 ms of the frame. The draft gave 11.2 ms and 21.2 ms; both are confirmed to within 0.5 ms.

## 6. Stress prediction (`SENSOR_COMPUTE_MS = 17`, everything else unchanged)

* **LevelSensor C:** about 17.14 ms (17 ms of burnCPU plus about 0.14 ms of ADC and overhead, as in the normal measurement). Part 2 should re-measure it.
* **Utilisation:** 17.14/20 + 2.15/100 + 30/200 = **1.028 (102.8 %)**. This is an overload, and the CPU is never idle.
* **Analytics misses every job.**
  * Analytics gets only 200 − 10·17.14 − 2·2.15 − about 0.1 ≈ **24.2 ms** of CPU in each 200 ms frame.
  * Job 0 is unfinished at its 200 ms deadline, so it is a **miss**.
  * Job 0 finishes at about **259 ms**. Response-time analysis gives R = 30 + 13·17.14 + 3·2.21 ≈ 259.4 ms.
  * The backlog grows by about 5.8 ms per frame, so all 150 Analytics jobs miss.
  * About 120 jobs complete within 30 s. The response time of completed jobs grows to about 6 s by the end of the run.
* **LevelSensor meets:** R ≈ 17.2 ms, or up to 17.7 ms when Link forwards a message during the job. 17.7 ≤ 20 ms, so there are no misses.
* **Telemetry meets:** R ≈ 19.3 ms ≤ 100 ms, so there are no misses.
* **Pump-off meets:** about **27.0 ms** from the sample (17.14 + about 9.9 + 0.04), and at most 37.7 ms with a busy link. Both are within 50 ms. Measured from `eventTimeUs`, the response stays at about 9.9 ms.
* **About 21 pump-off events instead of 22.**
  * Pump-off now completes 27 ms after the sample, which is after the next sample (20 ms later).
  * If the scripted level follows the pump GPIO, it overshoots by one step (to 3750) at HIGH and undershoots by one step at LOW.
  * One fill-and-drain cycle then takes about 1440 ms instead of 1360 ms.
* **Watchdog:** the IDLE task never runs. If the Arduino-ESP32 task watchdog checks the idle task (default timeout 5 s), expect `task_wdt` warnings from about t = 5 s. Record them in the report if they appear.

**Conclusion:** fixed priorities protect the safety path (LevelSensor → Link → PumpCtrl), while the non-critical, lowest-priority Analytics task absorbs the overload.

The draft said Analytics completes "about 26 of 30 ms" by 200 ms. The refined figure is 24.2 ms: the draft did not subtract the Link and PumpCtrl preemptions or the ADC time. The conclusion (job 0 misses) is the same.

## 7. Assumptions

1. **C values:** C equals the measured values in §1. The averages give the expected timeline and the maxima give the bound. Context switches, the tick ISR and queue operations each cost less than 0.05 ms and are either inside the measured C or neglected.
2. **Release:** all three periodic tasks are released at the same tick (t = 0).
3. **Tick:** the tick is 1 ms (`configTICK_RATE_HZ = 1000`, printed by the sketch). Times are in ms, from `esp_timer_get_time()` µs ÷ 1000.
4. **Transmission time:** `vTaskDelay(pdMS_TO_TICKS(10))` returns on the 10th tick interrupt after the call. A transmission that starts part-way through a tick therefore lasts between 9 and 10 ms (about 9.7 ms here). This is why Link forwards at 13.0 ms rather than 13.3 ms.
5. **Logging:** logging is buffered and printed by a task below Analytics, or after the run, so it adds no load to the measured jobs. The temporary `Serial.printf` in PumpCtrl is not included.
6. **No other competing tasks:** `loop()` deletes the Arduino loop task, and IDLE runs at priority 0.
7. **Scripted level:** the level starts at 2000 and changes by ±50 per sample. It first reaches HIGH at sample 34 (t = 680 ms), so no sensor message exists in the first 200 ms. Only one STATUS message competes in the prediction case.
8. **Periodic releases:** the periodic tasks use `vTaskDelayUntil`. A late job delays the next one, but releases stay at k·T.
9. **Time base:** all times are Wokwi simulated time. `burnCPU` is calibrated against `esp_timer` (2577 loop rounds per ms), so `burnCPU(n)` uses about n ms of CPU.
