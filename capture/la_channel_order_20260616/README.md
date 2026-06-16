# LA Channel Order Capture - 2026-06-16

This directory contains the corrected 40MHz PRLE PWM capture used to verify
the HB Probe LA channel order after the 16ch BitScrambler lane remap.

Files:

- `hbprobe_prle_40m_pwm_remap.sr`: sigrok capture generated from PRLE blocks
- `hbprobe_prle_40m_pwm_remap.dsl`: DSView-compatible conversion

Verified PWM mapping in the stable region:

| Source GPIO | Wired LA GPIO | Expected LA channel | Observed SR/DSL channel |
| --- | --- | --- | --- |
| GPIO26 | GPIO39 | CH0 | D0 |
| GPIO27 | GPIO40 | CH1 | D1 |
| GPIO28 | GPIO41 | CH2 | D2 |
| GPIO29 | GPIO42 | CH3 | D3 |

Measured stable-region rates at 40MHz sample rate:

| Channel | Rate |
| --- | --- |
| D0 | about 20MHz |
| D1 | about 10MHz |
| D2 | about 5MHz |
| D3 | about 2.5MHz |

The startup blank windows still exist in this capture and are not caused by
channel numbering. They are tracked separately as a PRLE/direct-capture startup
issue.
