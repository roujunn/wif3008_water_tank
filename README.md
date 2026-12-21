# wif3008_water_tank
Link: https://wokwi.com/projects/483037417037524993 

## Reproducing the Part 2 tests
- Sketch: `sketch.ino` (Part 2). All test inputs are in its `[TEST SETTING]` block.
- Normal test: `SENSOR_COMPUTE_MS = 1`. Stress test: `SENSOR_COMPUTE_MS = 17`. Nothing else changes.
- Each run measures 30 s and then prints a `SETTINGS` line, a timestamped trace (one row per job or message) and a `SUMMARY`.
- Logs: `logs/part2_normal.txt` and `logs/part2_stress.txt`. Re-check them with `python tools/check_part2_log.py <log>`.
- Full test plan, settings table and method: [docs/part2_tests.md](docs/part2_tests.md).

Part 3 (FIFO vs urgent-first) lives in [Part3/](Part3/README.md).
