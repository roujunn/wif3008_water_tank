# Part 3: Real-Time Communication Verification

Wokwi: https://wokwi.com/projects/483177406186050561

## Files
- `sketch.ino`: main code with Part 3 changes (built on the final Part 2 sketch)
- `diagram.json`: Wokwi wiring (ESP32-C3, slide potentiometer on GPIO1, LED on GPIO6)
- `logs/log1_fifo_check.txt`, `logs/log2_urgent_first_check.txt`: functional checks, one message waiting at a time (Seansean)
- `logs/A_fifo.txt`, `logs/A_urgent_first.txt`, `logs/B_fifo.txt`, `logs/B_urgent_first.txt`: raw logs of the Part 3 tests, 10 repeats each (Chien Ling)

## What Part 3 changes
- `linkQueue` split into `urgentQueue` and `routineQueue`
- Link picks the next message by `POLICY` (`FIFO` or `URGENT_FIRST`)
- Link sends one message at a time with a fixed 10 ms transmission delay, then forwards it to the receiver (PumpCtrl)
- `testSenderTask` sends a fixed, scripted workload so both policies get exactly the same input
- `SEL` lines log the delivery order, `MSG` lines log the end-to-end response time, `SEND` lines log the scripted event times

## Test settings (kept fixed for every run)
- `LINK_TX_MS` = 10 ms
- `SENSOR_COMPUTE_MS` = 1 ms (normal)
- `START_DELAY_MS` = 10 ms
- `TEST_START_MS` = 1015 ms (test t = 0, 5 ms after a sensor release)
- Urgent deadline = 20 ms (same for both policies)
- Tick rate = 1000 Hz (1 tick = 1 ms)
- Event time = time the test sender generates the message (`esp_timer_get_time()`)
- End-to-end response time = receiver done time − sender event time
- Slider kept at the bottom, so the level sensor sends no messages
- Telemetry STATUS messages switched off during Part 3 tests
- Repeats = 10 per run, 100 ms apart (10 samples per message)

## Workload
`testSenderTask` (priority 3) sends messages at fixed tick times using `vTaskDelayUntil`.
Routine messages use `CMD_PUMP_ON`, while urgent messages use `CMD_PUMP_OFF`.

| Workload | Messages (offset from test start) | Purpose |
|---|---|---|
| A | Routine at 0 ms, routine at 2 ms, urgent at 4 ms | When the first message finishes, both one urgent message and one routine message are waiting |
| B | Routine at 0, 1, 2 and 3 ms, urgent at 5 ms | Backlog: the urgent message waits behind four routine messages |

## How to repeat the tests
1. Open the Wokwi link above.
2. In `sketch.ino`, change the two lines under the `[TEST SETTING]` section:
   - line 28: `#define POLICY FIFO` or `#define POLICY URGENT_FIRST`
   - line 32: `#define TEST_MODE PART3_WORKLOAD_A` or `#define TEST_MODE PART3_WORKLOAD_B`
3. Make sure `SENSOR_COMPUTE_MS = 1`. Keep the slider at the bottom.
4. Start the simulation and wait until `TEST_END` appears (about 2.1 s).
5. Check the first test line to confirm the settings, for example: `PART3_TEST workload=A policy=FIFO tx=10 ms urgent_deadline=20 ms repeats=10 gap=100 ms`.
6. Copy the complete Serial Monitor output into a `.txt` file.

To run Part 2 tests again, change `TEST_MODE` to `PART2_RUN`.

| Run | POLICY | TEST_MODE | Log file |
|---|---|---|---|
| 1 | FIFO | PART3_WORKLOAD_A | `logs/A_fifo.txt` |
| 2 | URGENT_FIRST | PART3_WORKLOAD_A | `logs/A_urgent_first.txt` |
| 3 | FIFO | PART3_WORKLOAD_B | `logs/B_fifo.txt` |
| 4 | URGENT_FIRST | PART3_WORKLOAD_B | `logs/B_urgent_first.txt` |

## Prediction (before testing)
The prediction assumes that each message takes 10 ms to transmit and the receiver processing time is close to 0.

**Workload A.** The link sends R1 from 0 to 10 ms. At 10 ms, both R2 (arrived at 2 ms) and U (arrived at 4 ms) are waiting.
FIFO selects R2 because it arrived earlier, while urgent-first selects U because it is urgent.

| Policy | Predicted order | R2 | U | U within 20 ms? |
|---|---|---|---|---|
| FIFO | R1 → R2 → U | 18 ms | 26 ms | No |
| Urgent-first | R1 → U → R2 | 28 ms | 16 ms | Yes |

**Workload B.** After R1 finishes, four messages are waiting: R2, R3, R4 and U.

| Policy | Predicted order | R2 | R3 | R4 | U | U within 20 ms? |
|---|---|---|---|---|---|---|
| FIFO | R1 → R2 → R3 → R4 → U | 19 ms | 28 ms | 37 ms | 45 ms | No |
| Urgent-first | R1 → U → R2 → R3 → R4 | 29 ms | 38 ms | 47 ms | 15 ms | Yes |

## Results
All four runs were carried out on 21 Dec 2026 using Wokwi ESP32-C3 and the current `sketch.ino`.
Each workload was repeated 10 times, 100 ms apart, so every message has 10 samples.
Every `SEND` time was within 0.006 ms of the planned script, so both policies received the same workload.
All 10 repeats of a run gave the same delivery order, and the response times changed by less than 0.01 ms, so one value is shown for each message.

**Workload A** (R1 at 0 ms, R2 at 2 ms, U at 4 ms)

| Policy | Delivery order (10/10 repeats) | R1 | R2 | U | Urgent misses |
|---|---|---|---|---|---|
| FIFO | R1 → R2 → U | 10.06 ms | 19.06 ms | 28.06 ms | 10/10 |
| Urgent-first | R1 → U → R2 | 10.06 ms | 30.06 ms | 17.06 ms | 0/10 |

**Workload B** (R1 at 0 ms, R2 at 1 ms, R3 at 2 ms, R4 at 3 ms, U at 5 ms)

| Policy | Delivery order (10/10 repeats) | R1 | R2 | R3 | R4 | U | Urgent misses |
|---|---|---|---|---|---|---|---|
| FIFO | R1 → R2 → R3 → R4 → U | 10.06 ms | 20.06 ms | 30.06 ms | 40.06 ms | 49.06 ms | 10/10 |
| Urgent-first | R1 → U → R2 → R3 → R4 | 10.06 ms | 31.06 ms | 41.06 ms | 51.06 ms | 16.06 ms | 0/10 |

**Urgent deadline (20 ms):** FIFO missed 20 out of 20 urgent messages, while urgent-first missed 0 out of 20.

The message IDs in the logs start from 12 and skip one number between repeats, because the telemetry task still increases `nextMsgId` every 100 ms even though it sends no messages in test mode. The IDs are still unique and follow the correct arrival order.

## Prediction vs measured

| Case | Message | Predicted | Measured | Difference |
|---|---|---|---|---|
| A, FIFO | U | 26 ms | 28.06 ms | +2.06 ms |
| A, urgent-first | U | 16 ms | 17.06 ms | +1.06 ms |
| A, urgent-first | R2 | 28 ms | 30.06 ms | +2.06 ms |
| B, FIFO | U | 45 ms | 49.06 ms | +4.06 ms |
| B, urgent-first | U | 15 ms | 16.06 ms | +1.06 ms |
| B, urgent-first | R4 | 47 ms | 51.06 ms | +4.06 ms |

The actual delivery order and deadline results were the same as predicted in every repeat.

Each measured time is about 1 ms longer for every message delivered before it, plus 0.06 ms. After each message is delivered, the link selects the next message about 0.7 to 1.0 ms later. For example, in Workload A with FIFO: `SEL 13 − done 12 = 2009.079 − 2008.134 = 0.945 ms`.

This delay is most likely caused by the receiver's `Serial.printf`. Since PumpCtrl has a higher priority than the link task, the link task needs to wait for the print to finish before it can continue. This extra delay happens under both policies, so the comparison between FIFO and urgent-first is still fair.

## What the results show
- **Urgent-first helps urgent messages.**
    - The urgent message response time decreased from 28.06 to 17.06 ms in Workload A, and from 49.06 to 16.06 ms in Workload B.
    - With FIFO, the urgent message has to wait for every routine message that arrived before it, so its waiting time grows with the backlog.
    - With urgent-first, the urgent response stays about the same (17.06 and 16.06 ms), no matter how many routine messages are waiting.
- **Routine messages are delayed instead.**
    - Each routine message that gets skipped by the urgent message is delivered about 11 ms later.
    - For example, R2 in Workload A increased from 19.06 to 30.06 ms, and R4 in Workload B increased from 40.06 to 51.06 ms.
    - For a water tank system, this is acceptable because a delayed pump-off command could cause the tank to overflow, while a delayed status or pump-on message only slows down filling or monitoring.
    - However, if urgent messages arrived very often, routine messages could keep waiting for a long time (starvation).
- **Urgent-first cannot interrupt a message that is already being transmitted.**
    - In both workloads, the urgent message still needs to wait for R1 to finish sending.
    - Estimate (not tested): if an urgent message arrives just after a routine message has started transmitting, it may need to wait around 10 + 1 + 10 ≈ 21 ms and miss the deadline even with urgent-first.
    - This is because the policy only decides which waiting message should be sent next. It cannot interrupt the message that is currently being transmitted.