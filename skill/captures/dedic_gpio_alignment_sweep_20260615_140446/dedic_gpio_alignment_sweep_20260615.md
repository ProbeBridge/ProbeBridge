# ESP32-P4 Dedicated GPIO Alignment Sweep

- Generated: 2026-06-15 14:05:24
- Firmware ELF: `G:\agent_test_project\daplinkv2_hw\code\hbprobe\build\hbprobe.elf`
- Raw result directory: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446`
- Alignment iterations per run: `32768`; repeats: `5`
- Git HEAD: `85aa0db07fd9c5284024ebf8f47a71ff1f29600c`
- IDF: `v6.0.1-2-g81c82aab`
- Config note: this benchmark firmware disables ESP system memprot/PMP IDRAM split so IDF permits a small `MALLOC_CAP_EXEC` internal-RAM buffer for runtime-generated alignment loops.

## Summary

| Case | cycles/op min/med/max | cycles/period min/med/max | best pad | worst pad | best first CSR mod64 | worst first CSR mod64 |
|---|---:|---:|---:|---:|---:|---:|
| `csr-alt64-mask1` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 0 | 0 | 0 | 0 |
| `csr-alt64-mask3` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 0 | 0 | 0 | 0 |
| `csr-alt64-mask15` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 0 | 0 | 0 | 0 |
| `csrw-alt64` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 0 | 0 | 0 | 0 |
| `csr-set64` | 5.063/5.063/5.063 | n/a | 0 | 0 | 0 | 0 |
| `csr-clear64` | 5.063/5.063/5.063 | n/a | 0 | 0 | 0 | 0 |

## Full Padding Sweep

| Case | Pad NOPs | first CSR addr | mod16 | mod32 | mod64 | cycles/op median | cycles/period median | est MHz median |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `csr-alt64-mask1` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask1` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask3` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csr-alt64-mask15` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | 10.125 | 35.555 |
| `csrw-alt64` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | 10.125 | 35.555 |
| `csr-set64` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | n/a | n/a |
| `csr-set64` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | n/a | n/a |
| `csr-set64` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | n/a | n/a |
| `csr-set64` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | n/a | n/a |
| `csr-set64` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | n/a | n/a |
| `csr-set64` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | n/a | n/a |
| `csr-set64` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | n/a | n/a |
| `csr-set64` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | n/a | n/a |
| `csr-set64` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | n/a | n/a |
| `csr-set64` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | n/a | n/a |
| `csr-set64` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | n/a | n/a |
| `csr-set64` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | n/a | n/a |
| `csr-set64` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | n/a | n/a |
| `csr-set64` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | n/a | n/a |
| `csr-set64` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | n/a | n/a |
| `csr-set64` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | n/a | n/a |
| `csr-set64` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | n/a | n/a |
| `csr-set64` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | n/a | n/a |
| `csr-set64` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | n/a | n/a |
| `csr-set64` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | n/a | n/a |
| `csr-set64` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | n/a | n/a |
| `csr-set64` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | n/a | n/a |
| `csr-set64` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | n/a | n/a |
| `csr-set64` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | n/a | n/a |
| `csr-set64` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | n/a | n/a |
| `csr-set64` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | n/a | n/a |
| `csr-set64` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | n/a | n/a |
| `csr-set64` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | n/a | n/a |
| `csr-set64` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | n/a | n/a |
| `csr-set64` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | n/a | n/a |
| `csr-set64` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | n/a | n/a |
| `csr-set64` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | n/a | n/a |
| `csr-clear64` | 0 | `0x4ff2d940` | 0 | 0 | 0 | 5.063 | n/a | n/a |
| `csr-clear64` | 1 | `0x4ff2d944` | 4 | 4 | 4 | 5.063 | n/a | n/a |
| `csr-clear64` | 2 | `0x4ff2d948` | 8 | 8 | 8 | 5.063 | n/a | n/a |
| `csr-clear64` | 3 | `0x4ff2d94c` | 12 | 12 | 12 | 5.063 | n/a | n/a |
| `csr-clear64` | 4 | `0x4ff2d950` | 0 | 16 | 16 | 5.063 | n/a | n/a |
| `csr-clear64` | 5 | `0x4ff2d954` | 4 | 20 | 20 | 5.063 | n/a | n/a |
| `csr-clear64` | 6 | `0x4ff2d958` | 8 | 24 | 24 | 5.063 | n/a | n/a |
| `csr-clear64` | 7 | `0x4ff2d95c` | 12 | 28 | 28 | 5.063 | n/a | n/a |
| `csr-clear64` | 8 | `0x4ff2d960` | 0 | 0 | 32 | 5.063 | n/a | n/a |
| `csr-clear64` | 9 | `0x4ff2d964` | 4 | 4 | 36 | 5.063 | n/a | n/a |
| `csr-clear64` | 10 | `0x4ff2d968` | 8 | 8 | 40 | 5.063 | n/a | n/a |
| `csr-clear64` | 11 | `0x4ff2d96c` | 12 | 12 | 44 | 5.063 | n/a | n/a |
| `csr-clear64` | 12 | `0x4ff2d970` | 0 | 16 | 48 | 5.063 | n/a | n/a |
| `csr-clear64` | 13 | `0x4ff2d974` | 4 | 20 | 52 | 5.063 | n/a | n/a |
| `csr-clear64` | 14 | `0x4ff2d978` | 8 | 24 | 56 | 5.063 | n/a | n/a |
| `csr-clear64` | 15 | `0x4ff2d97c` | 12 | 28 | 60 | 5.063 | n/a | n/a |
| `csr-clear64` | 16 | `0x4ff2d980` | 0 | 0 | 0 | 5.063 | n/a | n/a |
| `csr-clear64` | 17 | `0x4ff2d984` | 4 | 4 | 4 | 5.063 | n/a | n/a |
| `csr-clear64` | 18 | `0x4ff2d988` | 8 | 8 | 8 | 5.063 | n/a | n/a |
| `csr-clear64` | 19 | `0x4ff2d98c` | 12 | 12 | 12 | 5.063 | n/a | n/a |
| `csr-clear64` | 20 | `0x4ff2d990` | 0 | 16 | 16 | 5.063 | n/a | n/a |
| `csr-clear64` | 21 | `0x4ff2d994` | 4 | 20 | 20 | 5.063 | n/a | n/a |
| `csr-clear64` | 22 | `0x4ff2d998` | 8 | 24 | 24 | 5.063 | n/a | n/a |
| `csr-clear64` | 23 | `0x4ff2d99c` | 12 | 28 | 28 | 5.063 | n/a | n/a |
| `csr-clear64` | 24 | `0x4ff2d9a0` | 0 | 0 | 32 | 5.063 | n/a | n/a |
| `csr-clear64` | 25 | `0x4ff2d9a4` | 4 | 4 | 36 | 5.063 | n/a | n/a |
| `csr-clear64` | 26 | `0x4ff2d9a8` | 8 | 8 | 40 | 5.063 | n/a | n/a |
| `csr-clear64` | 27 | `0x4ff2d9ac` | 12 | 12 | 44 | 5.063 | n/a | n/a |
| `csr-clear64` | 28 | `0x4ff2d9b0` | 0 | 16 | 48 | 5.063 | n/a | n/a |
| `csr-clear64` | 29 | `0x4ff2d9b4` | 4 | 20 | 52 | 5.063 | n/a | n/a |
| `csr-clear64` | 30 | `0x4ff2d9b8` | 8 | 24 | 56 | 5.063 | n/a | n/a |
| `csr-clear64` | 31 | `0x4ff2d9bc` | 12 | 28 | 60 | 5.063 | n/a | n/a |

## GPIO48 unroll128 External Capture

- SR: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedic_gpio48_csr_alt128_onebit_20260615_140520.sr`
- DSView: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedic_gpio48_csr_alt128_onebit_20260615_140520.dsl`
- Waveform stats: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedic_gpio48_csr_alt128_onebit_20260615_140520.waveform_stats.txt`
- Stable-window stats: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedic_gpio48_csr_alt128_onebit_20260615_140520.waveform_stats_stable.txt`
- Bench cycles/period: `12.078145981155108`
- Bench estimated MHz: `29.805899064449868`
- CPU cross-check: `29.879351 MHz * 12.078 cycles/period = 360.887 MHz CPU-equivalent`

Stable-window waveform stats:

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedic_gpio48_csr_alt128_onebit_20260615_140520.sr
signal: CH0
window: skip_before_s=0.001194930, skip_after_s=None
expected: 29.805899 MHz, period=33.550 ns
deviation threshold: +/-10.000%, gap threshold: 50.326 ns
edges processed: 524920
cycles measured: 262458

[frequency]
mean=29.879351 MHz, min=20.833333 MHz, max=31.250000 MHz, stdev=1.391801 MHz

[period]
mean=33.558 ns, min=32.000 ns, max=48.000 ns, stdev=1.961 ns

[duty]
mean=52.261%, min=47.059%, max=69.565%

[bursts]
burst count: 1
burst 1: rises=262459, periods=262458, estimated_duration=8805.606 us, start=0.001194962s, last_rise=0.010002526s

[inter-burst gaps]
none

[continuity]
cycles outside deviation threshold: 4101
gap cycles: 0
estimated missing cycles: 0
first deviation: cycle=2, t=0.001195038s, period=42.000ns, freq=23.809524MHz
RESULT: PASS (continuous, no gap detected)
```

## Evidence-Graded Conclusion

- The runtime-generated executable-IRAM sweep covers first-CSR address mod64 positions 0,4,8,...,60 for every tested loop.
- `csr-alt64-mask1`, `csr-alt64-mask3`, `csr-alt64-mask15`, `csrw-alt64`, `csr-set64`, and `csr-clear64` all measured 5.063 cycles/op median for every padding point in this run.
- Therefore the earlier mask15/csrw advantage over static mask1, and the earlier csr-set64 versus csr-clear64 difference, are not reproduced when the loop body is generated into the same 64-byte aligned executable RAM buffer with only padding changed.
- The best supported statement from this sweep is that the isolated dedicated GPIO 0x805 update path is about 5.06 CPU cycles per CSR-side-effect instruction in the tested configuration; the prior static-function differences are likely layout/compiler-wrapper effects, not a stable mask-dependent hardware limit.
- GPIO48 unroll128 external capture passes continuity in the stable window, but the measured waveform is about 29.88 MHz for this GPIO48 one-bit bundle path. That does not confirm the GPIO7 unroll128 35.7 MHz class on GPIO48.

## Evidence Notes

- The sweep changes loop-entry code placement with 0..31 explicit 32-bit NOPs after a 64-byte alignment directive.
- The `first CSR addr` column is returned by firmware from the runtime-generated executable IRAM buffer and is the address used for mod16/mod32/mod64 analysis.
- `generated_alignment_code_listing.txt` contains the generated instruction listing for every case/padding pair. Firmware objdump still records the generator and hot-call wrapper.
- If mask15 remains faster across many different first-CSR mod64 positions, code layout alone is not a sufficient explanation.
- If csr-set64 remains slower than csr-clear64 across the same padding sweep, the set/clear difference is likely not a single accidental alignment point.

## Raw Artifacts

- JSON: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_alignment_sweep.json`
- CSV: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_alignment_sweep.csv`
- Log: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_alignment_sweep.log`
- Full disassembly: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_full_disassembly.txt`
- Disassembly excerpts: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_disassembly_excerpts.md`
- Generated loop listing: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\generated_alignment_code_listing.txt`
- Symbol table: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_alignment_sweep_20260615_140446\dedicated_gpio_symbols.txt`
