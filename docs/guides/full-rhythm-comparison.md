# Common classical rhythm comparison

The optional `rhythm_reference_runner` composes all declared classical methods
from librosa, aubio, BTrack, madmom and Essentia behind one shared PCM frontend.
The method catalog records the actual public output ports, units, confidence
meanings, event policies, time bases and matching history origins. Diagnostic
methods are retained even when they have no tempo or event capability.

The current parallel implementation is a bounded pilot for one independent
Fourier tempogram, with a sequential fallback. Full-pipeline measurements
characterize current throughput, latency, results and bounded storage. This
acceptance sets no 15 FPS or real-time target. Parallelizing the remaining
graph is future work. Build and artifact provenance are described in the
[build reference](../reference/build-and-run.md).

Build the explicit research target, then inspect its catalog:

```powershell
rhythm_reference_runner.exe --comparison-catalog
```

A bounded synthetic run uses eight changing tones, rhythmic attacks, a silent
interval at 6–7 s, a tempo change at 8 s and a quarter-cycle phase advance at
10 s. It opens no audio device or speakers:

```powershell
rhythm_reference_runner.exe --full-comparison --synthetic --duration 15000 --output fresh-synthetic
```

A WAV run decodes mono once with explicit channel averaging, retains its native
sample rate, and feeds the same shared graph. A positive limit processes a
prefix; the intended full WAV extent remains recorded:

```powershell
rhythm_reference_runner.exe --full-comparison --input recording.wav --comparison-track-id local:recording --comparison-max-seconds 12 --output fresh-wav
```

`--packet-samples` accepts 1–4096 samples, including the regression sizes 97 and 4096.
The default shared frontend is 36000 Hz, 4096 samples, a periodic Hann window and
hop 600 (60 analysis frames per second), with snapshots refreshed every 0.2 s.
Use `--analysis-rate 80`, `--analysis-hop 601`, `--analysis-fs`,
`--analysis-fft` or `--grid-refresh` to select other explicit configurations.
An analysis rate that does not produce an integral hop requires an explicit hop.
The actual settings are part of the profile/configuration identity.

`--comparison-config path.json` reads a strict, at-most-1-MiB
`rhythm-comparison-config.v1` object containing a `librosa` object. All accepted
typed B controls are reachable: history/tempogram durations, Mel bands,
lag/frequency maximum, centering/detrending, grouped aggregation and selected
group, tempo aggregation/evidence/prior-shape parameters, DP tightness/trim,
ratio factors and explicit peak settings. Exact optional peak keys are
`pre_max`, `post_max`, `pre_average`, `post_average`, `wait`, `delta`, `normalize`
and `selection`. Unknown keys, wrong types and invalid combinations reject
atomically. External `log_prior` ports remain an advanced graph-project setting
and reject at this file boundary. `tests/data/rhythm-comparison-detrend.json`
demonstrates grouped, centered signed detrend with automatic complex-magnitude
ACF evidence. Every B catalog row exports actual defaults and effective settings.
A per-frame tempo vector explicitly selects its newest history row for current BPM.

`--comparison-family` and `--comparison-variant` mark selected rows in exported
metadata. Every method continues executing and every catalog row remains in the
measurement. These selectors never turn off analysis or manufacture a
`config_disabled` capability.

Each fresh instrumented output directory contains a loadable canonical `graph.json`,
`measurements.json` (`rhythm-measurements.v1`) and `manifest.json`. The export
keeps input SHA256, actual profile/configuration, every analysis frame, statuses,
raw method-specific confidence, snapshot revisions and publication lineage.
`available` with an empty event list, `no_result`, `unavailable` and `error`
remain distinct. Snapshot outputs use the matching history origin; an
available-empty output outside the snapshot refresh does not replace a prior
snapshot. A genuine refreshed empty result does replace it.
Freshness remains null until an actual publication exists. Profiles bind actual
configuration, build/hardware metadata, executable SHA256 and the optional
source-tree ID supplied by the final CMake configuration. An absent source ID
is explicitly null with a reason.
Observation and publication lineage are separate. Source epoch, producer or
generation changes, explicit frame discontinuities and physical hop gaps reset
the source origin and event identity once at the actual frame boundary.
Compatible graph revisions retain that source origin and event identity.
Valid later PCM packets continue after downstream arithmetic errors; the first
processing error, per-frame coverage and node errors remain exported, and the
runner exits 3 with `complete=false`. Rejected ingress stops processing.

Observation time is the shared analysis frame's audio time. Availability is the
external accepted PCM packet frontier set before synchronous processing. Several
frames produced by a 4096-sample ingress packet legitimately share availability.
History geometry, including the snapshot grid end, is never substituted for
physical publication availability. UI refresh does not drive this collector.

Profiling is instrumented. Exact frame and packet samples report nearest-rank
p50/p95/p99, maximum and the count strictly greater than 15000 µs. This historical
counter is diagnostic, not an acceptance threshold. Frame timing
covers a complete FrameBuffer frame publication, all data/control sibling routes
and synchronous descendants;
packet timing covers the entire ingress call, including source conversion,
resampling and framing. Frame scope excludes source resampling, framing
assembly/copy and the collector's post-hook finalization. Operation self costs are grouped by physical node and
analysis frame. Raw invocations retain original provenance and nonadditive
inclusive costs, including the separate packet/control domain. Inclusive costs
must not be summed. These measurements support no uninstrumented, real-time
deadline or microcontroller performance claim by themselves.
The monotonic `steady_clock` measures elapsed time on the synchronous processing
owner, including preemption. `packet_elapsed_us` includes offline queue waits.
The historical `frame_cpu_us` measures elapsed duration within a FrameBuffer
publication.
Telemetry records the actual processing process/thread identifiers. The cold
stage ledger records logical consumers through numeric, configuration and clock
dependencies and charges each physical stage once. Backend metadata resolves
the actual PCM RFFT backend ID, radix and dtype plus explicit Speex source/target
rates; an empty RFFT backend ID selects the built-in prepared RFFT implementation.

`--comparison-threads 1` uses the sequential graph. With 2 or 4 threads the
dispatcher still runs the shared PCM FFT and publishes results, while spare
threads compute the independent Librosa Fourier tempogram on owned snapshots.
The count includes the dispatcher. The prepared queue has eight slots. Offline
ingress waits for a slot and retries the same packet. EOF drains the queue before
export. The tempogram uses one numerical workspace per queued batch, with no
nested row pool. Artifacts record worker reservations and the ready, start,
finish and commit trace for each submitted snapshot. The shared RFFT records
entry and exit around the kernel call with the input frame identity. The
1/2/4-thread validation compares the same input, graph and outputs and reports
natural overlap with frame N+1 when the OS schedule produces it. A separate
`--comparison-controlled-overlap` synthetic two-thread run pauses the worker
after its first completed tempogram row, runs the actual shared RFFT for frame
N+1, then lets the worker finish its remaining rows. The RFFT interval excludes
the rendezvous. This establishes concurrent progress of two in-flight
operations under a controlled order. It does not measure natural overlap or
simultaneous CPU execution. An input ending at frame N tests bounded recovery
when the successor FFT is absent.

A delayed output retains
its source observation time and records the accepted PCM frontier at commit.

`--comparison-capacity` uses the same prepared graph, Session and ingress path,
with every method active. It disables output collection and per-operation clocks
and task traces, and writes the distinct `rhythm-capacity.v1` artifact
`capacity.json`. It records total processing time including the EOF drain,
exact complete-ingress packet costs, actual shared-RFFT frame count, node
calls/productions/errors, PCM extent and graph/input/binary identity. Per-frame
capacity quantiles remain null with a reason; packet cost is never divided by
frame count to invent a distribution. This artifact contains no quality
observations and must not enter the corpus evaluator. Both modes export raw
packet-domain timing rows separately from analysis frames.

The buffer ledger deduplicates explicit runtime allocations by physical storage
identity while inspecting the serialized context. Serialized stable IDs never
contain memory addresses. Aggregate admission and memory requirements are also
recorded. Opaque kernel/backend allocations and allocator/container overhead
remain explicitly unmeasured; the ledger is not a complete process-memory total.
Measured stack high-water, serialization temporary peaks and pinned consumer
peaks are explicitly unsupported rather than reported as zero.
Capture and operation storage are reserved before processing. Known capture,
sample and packet vector reservations must fit the retained admission budget
before feeding audio. Large packet/sample reservations reject before vector
allocation. Exhaustion is
recorded and makes the run incomplete instead of silently dropping samples.

`tests/platform/rhythm_comparison_cli_tests.py --runner <executable> --out <fresh-path>`
executes packet 97/4096, 80 Hz and hop 601 scenarios, validates the accepted schema,
checks per-frame coverage and the physical shared RFFT, and compares actual
packet-invariant predictions. It also checks real detrended configuration and
first/last always-on publications. Optional `--capacity` adds the distinct
capacity scenario in a coordinator-assigned isolated execution window. It does
not assert corpus recognition quality.
Completed synthetic runs export separate typed `synthetic-reference.json`
clock/onset references bound to the actual PCM hash. The CLI scenarios score
the saved predictions against these references after processing and save
`synthetic-evaluation.json`; references never enter the analyzer.

`tools/rhythm/run_full_comparison_corpus.py` runs explicitly selected local GMD
and MusicNet inventory members through the executable and only then normalizes
their separate labels and evaluates the saved predictions. Supply a frozen
`--manifest`, repeated `--track-id`, repeated `--root alias=directory`,
`--runner`, and a fresh `--out`. Labels and label paths are absent from the
analyzer command. It preserves original train/test/use roles and rejects
quarantined/holdout members. References retain typed GMD MIDI-clock semantics
and MusicNet note-onset stress semantics. Its explicit epoch mapping changes
only the reference epoch identifier to the actual finite runtime epoch; audio
times and labels remain unchanged. The corpus run manifest binds the executable,
local source extent, inventory, audio, predictions and normalized references by
SHA256. The MIDI normalizer requires the existing pinned `mido` environment.
