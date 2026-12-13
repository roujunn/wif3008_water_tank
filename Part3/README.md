# Part 3: Real-Time Communication Verification

Wokwi: https://wokwi.com/projects/483177406186050561

## Files
- sketch.ino: main code with Part 3 changes
- diagram.json: Wokwi wiring (ESP32-C3, slide potentiometer on GPIO1, LED on GPIO6)

## What Part 3 changes
- linkQueue split into urgentQueue and routineQueue
- Link picks the next message by POLICY (FIFO or URGENT_FIRST)
- Link sends one message at a time with a fixed 10 ms transmission delay
- SEL lines log delivery order; MSG lines log end-to-end response time

## How to run
1. Open the Wokwi link
2. Set POLICY on line 28 to FIFO or URGENT_FIRST
3. Start the simulation and open the Serial Monitor

## Test settings (keep fixed for both policies)
- LINK_TX_MS = 10 ms
- SENSOR_COMPUTE_MS = 1 ms (normal)
- START_DELAY_MS = 10 ms (common start for all periodic tasks)
- Event time = moment the sensor samples the level
- Urgent deadline = 50 ms
- Tick rate = 1000 Hz (1 tick = 1 ms)
- Workload: (to be added)

## Results
- Raw logs: (to be added)
