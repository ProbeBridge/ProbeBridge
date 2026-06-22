# ESP32-P4 Pair Word Load Bench

Minimal ESP-IDF app for comparing the two PRLE pair-word load schemes on
ESP32-P4:

- `shift_or`: original `p[0] | p[8] << 8 | ... | p[56] << 56`
- `byte_store`: write gathered bytes through a `uint8_t *` view of `uint64_t`

The benchmark keeps the hardware 16x4 group-major repack layout unchanged. One
32256-byte DMA block is generated in internal RAM, then each round scans all
eight pairs and all 504 pair words repeatedly.

Build with ESP-IDF:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\la_encoder\esp32p4_pair_word_bench
cmd /c "call G:\esp32-s3\esp-idf\export.bat >nul && idf.py build"
```

Flash/monitor:

```powershell
python .\flash_pair_word_bench.py -p COMx --monitor
```

Speed optimization is enabled by `sdkconfig.defaults`:

```text
CONFIG_COMPILER_OPTIMIZATION_PERF=y
```

The component also adds `-O3` for this benchmark source.
