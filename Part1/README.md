# Part 1: Architecture and Task Design

## Files
- `prediction.md`: scheduling prediction (Part 1.4), written and committed before the Part 2 tests
- `figures/fig1_architecture.png`: architecture and message path (report Figure 1)
- `figures/fig2_predicted_timeline.png`: predicted execution order, normal test, release at t = 0 (report Figure 2)
- `figures/fig3_stress_prediction.png`: predicted schedule in the stress test

## Inputs
The measured execution times (C) used in the prediction come from [`../Part2/logs/c_measurement.txt`](../Part2/logs/c_measurement.txt).

## Checked against
The prediction is compared with the measured trace in [`../Part2/part2_tests.md`](../Part2/part2_tests.md) and report Section 2.2.
