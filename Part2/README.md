# Part 2: Scheduling and Timing Verification

Wokwi: https://wokwi.com/projects/483037417037524993

## Files
- `sketch.ino`: main sketch. All test inputs are in its `[TEST SETTING]` block.
- `diagram.json`: Wokwi wiring (ESP32-C3, slide potentiometer on GPIO1, LED on GPIO6)
- `part2_tests.md`: full test plan, settings table, measurement method, results and interpretation
- `logs/c_measurement.txt`: measured execution time (C) of each task
- `logs/part2_normal.txt`: normal test trace and summary (also used for the Section 2.2 schedule check, rows 24–29)
- `logs/part2_stress.txt`: stress test trace and summary
- `tools/check_part2_log.py`: re-computes the results from the raw trace rows

## Reproducing the tests
- Normal test: `SENSOR_COMPUTE_MS = 1`. Stress test: `SENSOR_COMPUTE_MS = 17`. Nothing else changes.
- Each run measures 30 s, then prints a `SETTINGS` line, a timestamped trace (one row per job or message) and a `SUMMARY`.
- Re-check the logs (run inside this `Part2/` folder):

  ```
  python tools/check_part2_log.py logs/part2_normal.txt logs/part2_stress.txt
  ```

Step-by-step instructions: [`part2_tests.md`](part2_tests.md), section 2.
