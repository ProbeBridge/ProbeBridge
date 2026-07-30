# GW1N-9C MIPI DSI RX validation evidence

Date: 2026-07-30

This directory contains the ProbeBridge-side logs, CSV counter snapshots, and
the single-packet d5/22 trace used to validate ESP32-P4 DSI TX to
GW1N-LV9LQ144C6/I5 MIPI-IO DSI RX.

## Qualified result

The selected d5/25 `p2_f8_r1_c0` FPGA candidate passed:

- 5/5 starts at 945 Mbps/lane during the boundary sweep
- 20/20 independent one-second starts at 945 Mbps/lane
- 3/3 independent ten-second starts at 945 Mbps/lane
- 98,711,408,640 checked payload bits in total
- zero CRC16, sequence, and protocol errors

The final status is recorded in `p2_f8_r1_c0_final_status.log`.

## Boundary evidence

- `p2_f8_r1_c0_restart_900_925_950_10x1s.csv`: 900 and 925 Mbps
  passed 10/10; 950 Mbps passed 7/10.
- `p2_f8_r1_c0_restart_1000_20x1s.csv`: 1000 Mbps passed 19/20;
  the failed start did not reach payload measurement.
- `d5_25_probe_1050_1200.csv` and the per-PnR sweep files retain the
  1050-1200 Mbps exploratory failures.

## ProbeBridge build

The tested firmware was built with ESP-IDF 6.0.1 after:

- retaining DSI PHY clock-source state in a private wrapper compatible with
  the ESP-IDF 6.0.1 private bus layout; and
- extending the test-only lane-rate validation ceiling from 1000 to
  1200 Mbps/lane.

Tested `hbprobe.bin` SHA-256:

`4928ead2806157b4e872390cb36112811396e5df978af9dcf4658f1154cc6a44`
