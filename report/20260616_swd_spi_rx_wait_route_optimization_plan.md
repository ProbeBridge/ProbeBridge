# 2026-06-16 SWD SPI RX Wait And Route Optimization Plan

## Scope

This note reviews the current ESP32-P4 SWD SPI-assist hot path against the local ESP-IDF GP-SPI driver/LL code and the ESP32-P4 TRM excerpts. It focuses on the three largest measured read-transfer costs:

- `SPI RX wait`
- `IO -> SPI launch`
- `SPI -> IO / FIFO route`

No firmware behavior was changed in this task.

## Sources Checked

- Current project commit: `7623cdd`
- Local ESP-IDF commit: `81c82aab`
- Current hot path:
  - `code/hbprobe/main/hbprobe_dap.c`
  - `code/hbprobe/main/cmsis_dap/SW_DP.c`
  - `code/hbprobe/main/hbprobe_dedicated_io.h`
- ESP-IDF GP-SPI implementation:
  - `G:/esp32-s3/esp-idf/components/esp_driver_spi/src/gpspi/spi_master.c`
  - `G:/esp32-s3/esp-idf/components/esp_hal_gpspi/spi_hal_iram.c`
  - `G:/esp32-s3/esp-idf/components/esp_hal_gpspi/esp32p4/include/hal/spi_ll.h`
  - `G:/esp32-s3/esp-idf/components/soc/esp32p4/register/hw_ver3/soc/spi_struct.h`
- Local TRM excerpts:
  - `skill/trm_spi_page_2223.txt` through `skill/trm_spi_page_2230.txt`
- Waveform/timing baseline:
  - `report/20260616_swd_dedicated_marker_phase_timing_gpio32_gpio33.md`
  - `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.*`

## Baseline Evidence

Stable IDCODE read transfer, `dedic-spi-data34`, requested adapter 10 MHz, requested SPI data phase 32 MHz:

| Phase | Median |
| --- | ---: |
| request | 618 ns |
| turnaround + ACK sampling | 328 ns |
| ACK decode | 24 ns |
| IO -> SPI launch | 582 ns |
| read data SPI wait | 1266 ns |
| SPI -> IO restore / FIFO read | 432 ns |
| data unpack | 220 ns |
| parity decode | 46 ns |
| turnaround/output restore | 64 ns |

Important context:

- SWD decode is valid: repeated `read IDCODE / ack OK / data 0x6ba02477`.
- Data-phase CH9 waveform median period was previously measured around 32 ns, while `swd-status` reported `actual_khz=26666`. Future clock conclusions should use external CH9 waveform first, and keep status values as register-derived diagnostics.
- Existing high-clock retest showed `dedic-spi-data34` stable at 32 MHz request, wrong data at 36/40 MHz, and mostly protocol failure at 80 MHz.

## IDF And TRM Findings

The current SWD data RX hot path already bypasses the high-level IDF `spi_master` transaction scheduler. It writes GP-SPI registers directly, so queue, ISR, and FreeRTOS driver overhead are not the main cost in the measured `dedic-spi-data34` path.

ESP-IDF `spi_hal_user_start()` does:

```text
spi_ll_apply_config()
spi_ll_user_start()
```

The current hot path is already better for repeated same-shape RX because `cmd.update` is only applied when the SPI shape or bit length changes. In the steady read path, it mainly writes `GPSPI3.cmd.usr = 1` and polls `GPSPI3.cmd.usr`.

P4 LL/TRM relevant fields:

- `SPI_CMD_REG.update`: synchronizes APB-domain register writes into the SPI module clock domain.
- `SPI_CMD_REG.usr`: starts one user transaction and clears when done.
- `SPI_MS_DLEN_REG.ms_data_bitlen`: arbitrary bit length, register value is `bit_num - 1`.
- `SPI_USER_REG.sio`: 3-wire half-duplex MOSI/MISO shared line mode.
- `SPI_USER_REG.usr_miso` / `usr_mosi`: select data phase direction.
- `SPI_MISC_REG.ck_idle_edge` and `SPI_USER_REG.ck_out_edge`: implement SPI mode.
- `SPI_CLOCK_REG.clk_edge_sel`: supported on P4 and affects RX sampling phase.
- `SPI_DIN_MODE_REG` / `SPI_DIN_NUM_REG`: input delay controls in SPI module clock cycles.
- `SPI_DATA_BUF`: CPU FIFO result path used by the current short RX transaction.

TRM 43.5.9.5 confirms DMA-controlled configurable segmented transfer is GP-SPI2-only. GP-SPI3 does not support SCT. The current SWD data RX uses GP-SPI3, so SCT cannot be applied to it without moving this experimental path to GP-SPI2.

IDF's SCT API (`spi_device_queue_multi_trans`) is not suitable for the SWD hot path as-is because it allocates DMA-capable CONF buffers, builds descriptor chains, queues work, and relies on ISR completion. The TRM raw SCT mechanism is still useful for later long streaming experiments, but it is not the immediate fix for per-transfer SWD latency.

## Root Cause By Segment

### 1. SPI RX Wait

Measured median: `1266 ns`.

This is mostly wire time, not software spin-loop overhead. A 34-bit RX at 26.666 MHz is about `1275 ns`; a 34-bit RX at the measured 32 ns period is about `1088 ns`, leaving roughly `180 ns` for start/finish synchronization and polling quantization.

Improvement path:

1. Resolve the `actual_khz=26666` versus CH9 period mismatch by printing and capturing:
   - `GPSPI3.clock.val`
   - `GPSPI3.cmd.usr` start-to-first-SCK
   - last-SCK-to-`cmd.usr` clear
2. Add a sample-point sweep before claiming higher clocks:
   - current mode 2 baseline
   - toggle `SPI_CLOCK_REG.clk_edge_sel`
   - sweep `SPI_DIN_MODE_REG` / `SPI_DIN_NUM_REG` for the SIO input channel
3. Retest 32, 36, 40, 48, 60, 80 MHz with LA/SWD decode.

Expected gain if stable:

| RX clock | 34-bit wire time | Saving vs 1266 ns |
| ---: | ---: | ---: |
| 32 MHz | 1063 ns | ~203 ns |
| 40 MHz | 850 ns | ~416 ns |
| 60 MHz | 567 ns | ~699 ns |
| 80 MHz | 425 ns | ~841 ns |

The 36/40/80 MHz failures seen earlier mean this is not just a divider change; sample phase and input delay must be solved first.

### 2. IO -> SPI Launch

Measured median: `582 ns`.

Current steady path:

```text
hbprobe_dap_connect_swd_spi_rx_from_dedicated()
GPSPI3.cmd.usr = 1
```

`hbprobe_dap_connect_swd_spi_rx_from_dedicated()` currently changes the SWCLK GPIO matrix output source from dedicated GPIO to `SPI3_CK_PAD_OUT_IDX` and writes GPIO output enable. SWDIO remains dedicated/peripheral-OE released.

Likely contributors:

- one APB write to `GPIO.func_out_sel_cfg[SWCLK]`
- one APB write to `GPIO.enable_w1ts`
- `SPI_CMD_REG.usr` APB write
- GPIO matrix propagation before first SCK

Improvement path:

1. Split markers inside this phase:
   - route write start/end
   - GPIO enable write start/end
   - `cmd.usr` write to first SCK
2. Remove redundant `GPIO.enable_w1ts` if SWCLK output enable is already guaranteed in this mode.
3. Replace branchy route helpers with a dedicated fixed-mode helper for `dedic-spi-data34`:
   - cached SWCLK SPI route value
   - cached SWCLK dedicated route value
   - no `hbprobe_dap_dedicated_out_idx()` call on the hot path
   - no route-state verification in the steady path
4. Bigger fix: avoid this route switch entirely by making the request/ACK phase use SPI too, then keep SWCLK routed to SPI for the data RX phase.

The last item is the only path likely to make SPI assist clearly beat pure dedicated IO. Saving a few APB writes helps, but the per-transfer route switch is the structural cost.

### 3. SPI -> IO / FIFO Route

Measured median: `432 ns`.

Current steady path:

```text
rx0 = GPSPI3.data_buf[0].buf
rx1 = GPSPI3.data_buf[1].buf
hbprobe_dap_connect_swd_dedicated_input_from_spi_rx()
```

Restore helper currently:

- routes SWCLK back to dedicated output
- sets `s_swd_route`
- enables dedicated SWCLK output
- disables dedicated SWDIO output

Likely contributors:

- two CPU FIFO reads
- one GPIO matrix route write
- dedicated output-enable CSR writes

Improvement path:

1. Split markers inside this phase:
   - FIFO read only
   - SWCLK route restore only
   - dedicated OE enable/disable only
2. Test restore-before-FIFO-read versus FIFO-read-before-restore. APB accesses may serialize, but this is cheap to verify.
3. Remove redundant dedicated OE writes if state is already:
   - SWCLK output enabled
   - SWDIO output disabled
4. In `data34`, parity and one turnaround clock are already consumed by SPI. Therefore immediate restore is only needed before the next host-driven SWCLK edge. If the next phase is also SPI-driven, restore can be skipped completely.
5. Keep parity inside SPI (`data33`/`data34`) and keep using the fast unpack path; generic bit unpack should stay out of this path.

## Recommended Architecture Change

Current experiment accelerates only the read data bits:

```text
dedicated request -> dedicated turnaround/ACK -> SPI RX data -> dedicated parity/turnaround
```

This is too small a hardware-offloaded unit. The route and transaction overhead is comparable to the saved data-bit time.

Next experimental mode should be:

```text
SPI request + turnaround + ACK -> decode ACK -> SPI RX data/parity/turnaround
```

Properties:

- SWCLK route switches to SPI once at transfer start.
- If ACK is OK and it is a read, the data phase launches while SWCLK is still routed to SPI.
- If ACK is WAIT/FAULT/invalid, restore to dedicated/GPIO only for recovery.
- Request packet can use SPI command phase or MOSI data phase. If command value update forces `cmd.update` every request, compare against an 8-bit MOSI-data request shape.
- Data phase should use 34 bits first, because it already captures 32 data bits, parity, and one turnaround clock.

This corresponds to the dormant/experimental code areas:

- `HBPROBE_SWD_SPI_REQ_ACK_MIXED`
- `HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED`
- `HBPROBE_SWD_SPI_FAST_SHAPE_REQ_ACK12`
- `HBPROBE_SWD_SPI_FAST_SHAPE_RX36`

These should remain vendor/test modes until LA capture and 1000/1000 IDCODE/AP reads are stable.

## Test Plan

1. Add marker sub-phases without changing SWD behavior:
   - route-to-SPI write
   - SWCLK OE write
   - `cmd.usr` write to first SCK
   - last SCK to `cmd.usr` clear
   - FIFO read
   - route-to-dedicated write
   - dedicated OE writes
2. Run current `dedic-spi-data34` at 32 MHz and produce a new CH3/CH4 timing table.
3. Remove one redundant operation at a time and verify each with LA:
   - skip SWCLK GPIO enable write
   - skip redundant dedicated OE writes
   - reorder FIFO read/restore
4. Add clock/sample sweep:
   - `clk_edge_sel = 0/1`
   - DIN delay mode/num sweep for the SIO input signal
   - 32, 36, 40, 48, 60, 80 MHz
5. Add `spi-reqack12-rx34-stay` vendor mode and compare:
   - correctness: 1000/1000 IDCODE reads, AP reads, RAM readback
   - LA decode: request/ACK/data/parity positions
   - cycles per transfer versus pure dedicated
6. Only after vendor mode is stable, consider merging the selected fast path into native CMSIS-DAP transfer handling.

## Expected Outcome

Small local cleanups should save tens to low hundreds of nanoseconds. The larger expected gain is from eliminating one or both route switches:

- `IO -> SPI launch`: ~0.58 us
- `SPI -> IO/FIFO route`: ~0.43 us

Avoiding both in the steady read path is about 1.0 us, or about 360 CPU cycles at 360 MHz. Combining that with a stable 40 MHz or higher SPI RX data phase could plausibly beat the current pure dedicated path. Data-only SPI assist is unlikely to win consistently because the hardware-offloaded unit is too small.

## Risks And Open Questions

- 36/40 MHz previously produced shifted/wrong data. Input timing must be solved before using higher SPI clocks.
- `cmd.update` cost returns if request values are carried through the SPI command register every transfer. MOSI-data request shape may be faster.
- GP-SPI2 SCT is not a direct SWD fix, because current SWD data RX is GP-SPI3 and SCT's CONF state can introduce segment gaps. Use SCT only for separate long-transfer experiments.
- Any change to native DAPLink behavior should wait until the vendor mode is stable and waveform-proven.
