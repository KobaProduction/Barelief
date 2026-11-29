# ESP32: controlled spectral representation → Essentia Flux / Degara

**Isolated research firmware**, not the production Barelief graph or a
representative evaluation of music beat tracking. The implementation reuses
portable Barelief DSP components, including AGPL-licensed Essentia-derived
rhythm_reference_ports, whose corresponding license obligations remain in force.

## Variants and controls

All modes use the same deterministic PCM16 48 kHz input, SpeexDSP fixed Q15
quality 5 → PCM16 36 kHz, periodic Hann4096, radix-2 RFFT4096, fixed Billboard
gain, hop600 (60 frames/s), spectral Flux L1 absolute differences (not half
wave), and Degara on every 480-frame / 8-second block. Phase is not computed.

* **full**: compensated 2049 Float32 magnitudes → Flux → Degara; **no full
  spectral history stored on chip**.
* **compact**: 48 seven-region band maxima, UInt8 quantizer with fixed [0,1]
  scale, decode /255 → the same Flux and Degara. A 512×48 UInt8 history is
  stored. Maxima are selected using corrected squared amplitude, with square
  root only for the winning bin.
* **compact-notes**: the same compact rhythm path plus optional 48 interpolated
  C3–B6 channels from the same FFT; a 512×96 UInt8 history. Notes are not
  submitted to Flux. This mode **builds but was not tested on the board**.

The source generator produces exactly the same synthetic 120 BPM PCM16
signal (decaying 110 Hz attacks and a 440 Hz tone) in each firmware mode;
generation is excluded from timing. This is not streamed real music, I2S or
Bluetooth. No full-spectrum spectral history is stored during the full
benchmark. Three 8-second blocks, 1440 frames, run on each variant.

## Reproducible build / safe hardware run

Target: ESP32-D0WD-V3, 240 MHz CPU, 80 MHz SPI flash, ESP-IDF 6.1,
Xtensa GCC 15.2, pinned ESP-DSP at commit
a53a0756833c045311ea1d79a2badf495cdfde4c.
The Python builder checks that ESP-DSP revision. Its default source path
refers to a pinned cache in the nearby standalone-spectrum worktree;
--dsp-source PATH overrides this path in another installation.
The current build uses the shared ESP32 SDK. Set `BDSP_SOURCE_DIR` in the
checkout's `.env.local` or pass `--bdsp-source PATH` for the pinned BDSP sources.
The `esp32-essentia-beat` quality profile compiles the `compact-notes` variant
with Espressif Clang.

Windows PowerShell, from this benchmark directory, in the configured IDF
environment:

    python build_beat.py full
    python build_beat.py compact
    python build_beat.py compact-notes

Build output is isolated under cmake-build-release/esp32-beat-{variant}
and logs are stored in the ignored .agent-workspace directory.
The standard tests and CMake of other worktrees are not modified.

**Do not flash without an existing independently saved 4 MiB original flash
backup whose SHA-256 and board MAC are known and verified.**
The runner accepts --port, --expected-mac, --backup, --sha256 and
--evidence (new run-specific directory). Run

    python run_beat.py --help

for invocation details. It verifies CH340 and the board identity, writes and
checks both images (full then compact), records UART metrics, attempts to
restore the whole original flash even after processing failure, reads back
all 4 MiB, and requires the **same SHA-256** as the original backup. Do not
overwrite previous machine evidence. A host interruption or lost power
during flashing is not power-loss-safe; preserve the recovery image.

For synthetic on-board beat accuracy on the generated PCM, run:

    python evaluate_synthetic.py PATH_TO_EVIDENCE_DIRECTORY

The evaluator uses 48 known pulse labels at t=0.5..24.0 s and excludes
the unavailable onset at t=0 before the first complete FFT window.
Predictions get a fixed window-centre time offset of 4096/(2×36000) seconds,
without tuning it separately for each variant. Ordered maximum-cardinality
matching is within ±70 ms; resampler latency is not separately corrected.

## ESP32 measurements, 6 November 2026

An actual ESP32-D0WD-V3 with **no PSRAM** completed both test profiles.
The original 4 MiB flash was backed up, restored, read back in full and
verified by a matching SHA-256. The raw evidence and manifest are in
.agent-workspace/esp32-beat-20261106/.

The statistics below use 1440 processed frames and 512 stored timing
samples after initial history warm-up; 3 Degara block-end timings.

| Metric | Full 2049 Float32 | Compact 48 UInt8 |
| --- | ---: | ---: |
| Firmware application binary, B | 336,640 | 353,568 |
| Prepared free internal RAM, B | 35,480 | **61,996** |
| Prepared FFT workspace, B | 24,592 | 24,592 |
| Prepared Flux workspace, B | 40,980 | **960** |
| Prepared Degara workspace, B | 58,824 | 58,824 |
| Prepared beat-summary workspace, B | 9,756 | 9,756 |
| Static pipeline object incl. history, B | 87,776 | 104,160 |
| Actual spectral history storage, B | **0** | 24,576 |
| Minimum remaining main-task stack, B | 10,148 | 9,956 |
| Full-frame p50, ms | 6.847 | **4.518** |
| Full-frame p99, ms | 7.494 | **5.147** |
| Flux p50, ms | 1.962 | **0.117** |
| Degara 8s block max, ms | 16.415 | 16.260 |
| Worst frame incl. block Degara, ms | 23.270 | 20.787 |
| Observed >15 ms deadline misses | **4** | **4** |
| Synthetic Beat F1, 70ms tolerance | 1.000 (48/48) | 0.989 (47/48) |

Both detected approximately 120 BPM on all three blocks (compact first
block 120.296 BPM, others ~120). This is **one synthetic signal**, not
statistically representative beat quality. At these conditions compact
reduced frame p99 by **2.347 ms (31.3%)** and increased free internal RAM
by **26,516 B**. At 60 fps the 8-second Degara block itself takes ~16ms;
neither mode met a strict 15ms **per-frame** computational deadline.
A separate schedule, incremental processing or optimization of that stage
would be required. Do not equate p99 of 512 ordinary samples to WCET.

## 80-second storage is hypothetical

At 60 frames/s, **4800 rows** of history contain:
* full 2049 Float32: 39,340,800 B = 37.5 MiB;
* only 48 UInt8 bands: 230,400 B = 225 KiB;
* 48+48 UInt8 bands and notes: 460,800 B = 450 KiB.

These are capacity calculations, **not actual allocations in the full MCU
mode**. The 80-second compact history cannot fit in the remaining internal
RAM of this board. It would require external storage, a different hardware
budget or a changed retention policy. The full tested mode stores no such
history, therefore no measured whole-pipeline 171× RAM saving is claimed.

## Separate desktop real-music evidence and limitations

The preexisting PC comparison in
cmake-build-release/essentia-matched-verified/report.md covers six Groove
MIDI Dataset excerpts: BPM ±4% 21/24 full vs 22/24 compact, beat F1 ±70ms
0.539 full vs 0.614 compact. **Those values were not reproduced using real
music on the ESP32.** Audio-replay and label-aligned hardware quality
comparison remain unverified.

The detector's Flux is shared between both modes, but desktop graph heap
measurements are not transcribed as ESP32 resource evidence. Other heap use
includes Speex coefficients/state and allocator overhead, not all separated
numerically. The image size is flash program size, not chip flash utilization
of a complete production system.

The November 6 measurements used the original research firmware. The current
benchmark links the shared ESP32 SDK and composes the Degara stages from the
current rhythm primitives. The recorded board timings apply to the original
firmware.
