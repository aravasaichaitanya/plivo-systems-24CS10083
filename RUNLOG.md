# Experiment log

All runs used the supplied harness and 30-second duration unless noted. The
Windows workspace compiled the same C sources with MinGW/Winsock; the grading
Makefile remains the standard POSIX build.

| Run | Profile | Delay | Misses | Miss % | Overhead | Result | Change / reason |
|---|---|---:|---:|---:|---:|---|---|
| 1 | A_mild | 120 ms | 1 / 500 | 0.20% | 1.71x | VALID | Initial 3-data/2-parity FEC trial. |
| 2 | B_moderate | 120 ms | 5 / 500 | 1.00% | 1.71x | VALID | Initial 3-data/2-parity FEC trial; longer run was needed to expose burst/timing misses. |
| 3 | A_mild | 100 ms | 0 / 500 | 0.00% | 1.71x | VALID | Initial 3-data/2-parity FEC trial. |
| 4 | B_moderate | 100 ms | 41 / 1500 | 2.73% | 1.71x | INVALID | Initial 3+2 design; replaced after moderate-profile stress test. |
| 5 | B_moderate | 120 ms | 30 / 1500 | 2.00% | 1.71x | INVALID | Initial 3+2 design; recovery capacity was insufficient for longer loss clusters. |
| 6 | B_moderate | 100 ms | 5 / 1500 | 0.33% | 1.79x | VALID | Final 4+3 hybrid, seed 1. |
| 7 | B_moderate | 80 ms | 644 / 1500 | 42.93% | 1.79x | INVALID | Final design; four-frame parity arrives too close to the deadline under B jitter. |
| 8 | A_mild | 80 ms | 10 / 1500 | 0.67% | 1.79x | VALID | Final 4+3 hybrid, seed 1. |
| 9 | B_moderate | 100 ms | 8 / 1500 | 0.53% | 1.79x | VALID | Final 4+3 hybrid, seed 2. |

## Locked choice

Use --delay_ms 100 for grading. It is the lowest tested delay that stayed
valid on both supplied profiles across the full 30-second runs, while keeping
the final design below the 2.0x bandwidth cap.
