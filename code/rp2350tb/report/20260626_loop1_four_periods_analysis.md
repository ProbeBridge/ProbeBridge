# Loop1 Four-period Observation Analysis

Date: 2026-06-26

## Observation

- The start-time 16-channel short pulse is gone after moving the PIO pin claim
  behind buffer fill and DMA pre-arm.
- A requested `loops=1` waveform still appears to show four counter periods on
  the channel being inspected as `txd15`.

## Expected Behavior

For `counter16`, one loop is exactly:

```text
0x0000..0xffff
```

That is 65536 transmitted samples.

Expected high-window count across one loop:

```text
txd15: 1 high window
txd14: 2 high windows
txd13: 4 high windows
```

Therefore, a signal with four high windows over one `counter16` loop matches
bit 13 behavior, not bit 15 behavior.

## Firmware-side Evidence

After the latest flashed firmware, command status for `loops=1` reported:

```text
burst=65536 sent=65536 blocks=8 dma=0 fifo_empty=1
```

This means the firmware state machine and DMA accounting completed one
65536-sample loop, not four loops. `loops=4` and `loops=5` also reported the
expected 32 and 40 DMA chunks respectively.

## Most Likely Cause

The remaining four-period observation is most consistent with a channel mapping
or decoder bit-order issue:

- the physical analyzer channel being interpreted as `txd15` may actually be
  connected to GP13 / `txd13`;
- or the decoder data-line order may be assigning the physical `txd13` signal
  to logical bit 15;
- or the capture view is counting a lower bit while labeling it as `txd15`.

## Recommended Pin Mapping Check

Use the HID GPIO command with PIO TX stopped and check which analyzer channel
goes high:

```powershell
python tools/gpio_hid.py 15 1 --hold-us 1000000
python tools/gpio_hid.py 14 1 --hold-us 1000000
python tools/gpio_hid.py 13 1 --hold-us 1000000
```

Expected:

```text
GP15 -> analyzer CH15
GP14 -> analyzer CH14
GP13 -> analyzer CH13
```

If `GP13` appears on the channel being inspected as `txd15`, the four-period
waveform is explained by wiring or decoder mapping, not by the loop count.
