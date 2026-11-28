# FullComparison on a desktop PC

The optional research composition runs the complete classical catalog in one
`PreparedGraph`. Mono PCM passes through SpeexQ15 quality5 to36000Hz, periodic
Hann4096 and hop600 (60Hz). One PCM RealFourier produces2049 bins including DC
and Nyquist; useful views select bins1..2048. The independent512×96 UInt8
observer contains48 broad bands and48 MIDI48..95 bands. Billboard compensation
is confined to that observer. Algorithm histories retain their own durations.

Configure the desktop `release` preset with
`-DBARELIEF_RHYTHM_REFERENCE_GUI=ON`, then explicitly build
`rhythm_reference_runner` and `core_app`. With `BUILD_TESTING`, research executables
are included in ALL so their registered tests have current binaries; without
tests, the research target remains an explicit build. The GUI uses the common
runtime coordinator and the configurable compute pool, default4 workers.
Its editor uses the selected research admission limits. Local cold CONTROL
projection has an explicit8MiB envelope and16MiB additional conservative
ownership reservation; ordinary and remote peer envelopes retain their4MiB
bounds. Connected peers still enforce their independently registered limits.
On Windows, the isolated offscreen rendering test needs installed fonts:
set`QT_QPA_FONTDIR=C:/Windows/Fonts` for the test process. The test checks
actual Latin and Cyrillic glyph support before saving its Light/Dark images.

Print the complete logical catalog:

```powershell
./cmake-build-release/bin/rhythm_reference_runner --comparison-catalog
```

Run deterministic changing eight-tone PCM with rhythm/silence transitions,
without playback. The output directory must not already exist:

```powershell
./cmake-build-release/bin/rhythm_reference_runner --full-comparison --synthetic --duration 12000 --packet-samples 4096 --output comparison-synthetic
```

Run an actual WAV through the same graph:

```powershell
./cmake-build-release/bin/rhythm_reference_runner --full-comparison --input recording.wav --comparison-track-id dataset:track --comparison-max-seconds 12 --output comparison-recording
```

`--analysis-rate 80` selects hop450 at36000Hz. `--analysis-hop 601` retains
the exact rate36000/601. `--grid-refresh` sets the physical snapshot period,
rounded upward to complete frames. Family/variant selectors mark observations;
all catalog members continue executing. Use `--help` for the complete CLI.

Each run exports a loadable canonical `graph.json`, actual `measurements.json`
using `rhythm-measurements.v1`, and a manifest. Input hashes identify file bytes,
or explicitly declared little-endian generated Float32 PCM. Configuration
identity binds graph and controls. Labels never enter the analyzer. The
[separate evaluator](rhythm-corpus-measurements.md) consumes typed references.

Observations distinguish available-empty, no result, unavailable and error.
Unsupported tempo/beat capabilities are explicit. Raw confidence retains its
method-specific units. Snapshot paths are revisable and carry matching source
origin/extent; off-cadence empty outputs are not new snapshots. Event time,
observation time, external processed-audio frontier at publication, and wall
computation time remain separate. Predictor diagnostics are not confirmed events.

Instrumentation observes existing operation boundaries. Self costs can be
attributed to unique operations; inclusive costs nest and are nonadditive.
Frame timing covers a complete FrameBuffer publication, all data/control
siblings and synchronous descendants, excluding resampling and frame assembly.
Packet timing covers complete ingress, including resampling/frame accumulation.
Exact quantiles, maxima and strict costs greater than15ms describe those scopes.
Both scopes measure elapsed steady-clock wall time, including preemption;
legacy export keys containing`cpu_us` do not measure OS thread CPU time.
Instrumentation/collection add overhead. Explicit runtime buffers are reported
once by physical storage identity. Opaque kernel/backend allocations and
allocator overhead remain unmeasured; admission totals are not process RSS.

The baseline uses one thread. `--comparison-threads 2` or `4` includes the
dispatcher in the thread budget and offloads the independent Librosa Fourier
tempogram on owned snapshots. The measurement includes ordered commit and a
per-task lifecycle trace. PC measurements establish neither an MCU15ms guarantee
nor recognizer accuracy. GMD MIDI-clock references differ from perceptual beats;
MusicNet note onsets differ from beat/tempo groundtruth. Reports cannot establish
an unspecified accuracy target or the uniqueness of a research hypothesis.

Compatible Apply reuses one immutable runtime profile and the same operation
factory instances. Reconstructing a factory/profile changes its identity and
requires a fresh context and source refill. Context clone preserves owning
state; inherited D/E operations that declare reset on reprepare still do not
promise bitwise continuation across Apply.
