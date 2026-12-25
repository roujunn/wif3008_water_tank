# WIF3008 Real-Time Systems: Water Tank Control (Group 3)

A FreeRTOS water tank controller on a simulated ESP32-C3-DevKitM-1 (Wokwi, Arduino template).
When the level sensor reads HIGH, the inlet pump must be switched off within 50 ms.

| Folder | Part | Contents |
|---|---|---|
| [`Part1/`](Part1/README.md) | Architecture and task design | Scheduling prediction, architecture and timeline figures |
| [`Part2/`](Part2/README.md) | Scheduling and timing verification | Main sketch, normal and stress test logs, log checker |
| [`Part3/`](Part3/README.md) | Real-time communication (FIFO vs urgent-first) | Part 3 sketch, workload A/B logs |

## Wokwi projects

| Part | Link | Sketch |
|---|---|---|
| Part 2 | https://wokwi.com/projects/483037417037524993 | `Part2/sketch.ino`, `Part2/diagram.json` |
| Part 3 | https://wokwi.com/projects/483177406186050561 | `Part3/sketch.ino`, `Part3/diagram.json` |

Both sketches use the same board, wiring, tasks and priorities. Part 3 replaces the single link queue with
urgent and routine queues, adds the FIFO / urgent-first selection and a scripted test sender.

## How to reproduce

- **Part 2 tests:** see [`Part2/README.md`](Part2/README.md).
- **Part 3 tests:** see [`Part3/README.md`](Part3/README.md).

Submitted commit: `[fill in hash]`
