# Common classical rhythm comparison

The optional `rhythm_reference_runner` composes all declared classical methods
from librosa, aubio, BTrack, madmom and Essentia behind one shared PCM frontend.
The method catalog records the actual public output ports, units, confidence
meanings, event policies, time bases and matching history origins. Diagnostic
methods are retained even when they have no tempo or event capability.

The prepared scheduler covers the entire graph, using the existing numerical
operations with exclusive ownership of each prepared state/workspace. Independent
ready branches can compute concurrently; ordered streams and joins retain their
causal ordering. The coordinator publishes results separately from the compute
workers. Full-pipeline measurements characterize throughput, latency, results
and bounded storage; there is no 15 FPS or real-time guarantee. Build and artifact provenance are described in the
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

The desktop FullComparison menu selects power-of-two zero padding for the signed
linear Librosa autocorrelation. The analysis window, lag coordinates and grid
cadence stay the same. The diagnostic runner defaults to the source recipe's
2/3/5-smooth size. Method settings record the choice and the desktop graph
stores its selection explicitly.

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
Capture pairs snapshot results and geometry from the same causal observation
and publication. Either callback may arrive first. Capture retains the first
part in prepared bounded storage and publishes once, at the frontier where
both parts are present. An unavailable or failed result keeps its own
status and arrival frontier. A nonempty result still missing matching
geometry at drain is reported as unavailable and makes the capture incomplete.
Per-endpoint diagnostics count unpaired geometry and empty or zero results.
The Madmom packet parity check compares the full
12-second runs at 4096 and 97 samples per packet, including all peak snapshots
and the previously missing refresh at observation 396.
Freshness remains null until an actual publication exists. Profiles bind actual
configuration, build/hardware metadata, executable SHA256 and the actual
`BARELIEF_BUILD_ID` supplied by the final CMake configuration. A conflicting
cached source-tree hint is rejected during configuration; an old hint cannot
label a freshly built executable.
Observation and publication lineage are separate. Source epoch, producer or
generation changes, explicit frame discontinuities and physical hop gaps reset
the source origin and event identity once at the actual frame boundary.

`--comparison-causal-metrics` adds bounded evidence to an instrumented
`--full-comparison` run. The runner checks the combined recorder budget before
allocating the PCM, sample, and causal records.
Packet rows retain a monotonic PCM offer timestamp before the first admission
attempt, including offline backpressure before acceptance. The accepted ticket
joins that timestamp to committed output callbacks for the frontend frame,
shared RFFT real output and declared method result ports. These elapsed times
use the monotonic clock. Signal availability still uses accepted PCM samples.
The report counts excluded callbacks, missing identities and storage truncation.
Routed trigger records identify the actual producer and consumer invocations.
A longest chain over these records is a lower bound that covers routed inputs.
Held values, state and resource ordering, and sink dependencies are outside
this trace.

Each measured thread reports its OS thread ID and CPU counter delta. The
coordinator spans processing entry through EOF drain. A worker spans its first
task start through its last task finish. Serial compute is part of the
coordinator's interval. Process CPU is sampled separately over the instrumented
run. The thread report samples affinity at the first boundary and rounding and
applicable MXCSR controls at both boundaries. On Windows it reports the observed
primary group mask and selected or inherited CPU sets separately. Optional OS
queries return null when unavailable. Recorder bytes distinguish occupied
records from reserved storage. They exclude allocator overhead and cold JSON.
The report records the Windows stack's virtual reservation and samples its
committed pages at the first measured entry and after drain. The greater
sample is a lower bound on peak committed bytes for the instrumented thread.
Stack bytes used and their high-water mark remain unmeasured. Capacity mode
keeps this recorder disabled.
Compatible graph revisions retain that source origin and event identity.
Valid later PCM packets continue after downstream arithmetic errors; the first
processing error, per-frame coverage and node errors remain exported, and the
runner exits 3 with `complete=false`. Rejected ingress stops processing.
The runner attributes execution failures by the failing node and accepted PCM ticket. When
the failure belongs to an actual analysis window, methods downstream of that
node report `error` for that observation, with the causal ticket, numeric
status and failure count in `execution_error`. If several failures affect the
same row, its summary reports the lowest failing node ID and then numeric status.
The method's endpoint diagnostics still describe
actual endpoint deliveries. A packet-domain failure can make an affected
method's unobserved rows for that packet `unavailable`. The runner keeps the
actual analysis window boundaries and any observed publications.
The accepted packet's `packet_timings` row has an `execution_error` summary
with the ingress ticket, node, numeric status, count and affected methods.
The list covers every method affected by any failed invocation in the packet.
If several invocations fail, node and status follow the same ordering as the
window error summary. The receipt remains present with zero analysis windows.

Observation time is the shared analysis frame's audio time. The actual
publication frontier is the accepted PCM extent at owner commit. Several frames
from a 4096-sample ingress packet can share this frontier. Method observations
are read in source order, so a delayed earlier row can hold back the ordered
availability of a later row. `t_publication_available_s` and event availability
preserve actual commit frontiers when this happens.
History geometry, including the snapshot grid end, is never substituted for
physical publication availability. UI refresh does not drive this collector.

Profiling is instrumented. Exact frame and packet samples report nearest-rank
p50/p95/p99, maximum and the count strictly greater than 15000 µs. This historical
counter is diagnostic. Frame timing (`kernel_elapsed_sum`) adds the measured
self intervals of kernels associated with an actual FrameBuffer window. Worker
intervals can overlap. Packet timing covers the entire ingress call, including
admission waits. Operation self costs are grouped by physical node and
analysis frame. Raw invocations retain original provenance and nonadditive
inclusive costs, including the separate packet/control domain. Inclusive costs
must not be summed. These measurements support no uninstrumented, real-time
deadline or microcontroller performance claim by themselves.
The monotonic `steady_clock` measures elapsed time on the synchronous processing
owner, including preemption. `packet_elapsed_us` includes offline queue waits.
The historical `frame_cpu_us` field summarizes the per-window kernel elapsed sums.
Telemetry records the actual processing process/thread identifiers. The cold
stage ledger records logical consumers through numeric, configuration and clock
dependencies and charges each physical stage once. Backend metadata resolves
the actual PCM RFFT backend ID, radix and dtype plus explicit Speex source/target
rates; an empty RFFT backend ID selects the built-in prepared RFFT implementation.

`--comparison-workers P` selects 1…16 computing workers, default 4, excluding
the coordinator and GUI. `--comparison-serial` selects the serial oracle.
The retained parser alias `--comparison-threads N` interprets 1 as the serial
oracle and larger N as N−1 compute workers; it does not create another pool.
All methods share one frontend and the same Core scheduler. Continuing nodes
have one writer. Audited pure Projection/parameter-only Convolution bindings
may use two disjoint cold-prepared invocation workspaces; a bounded local
frontier preserves per-port publication order. Nested row pools are disabled. The selected
Fourier/resampling backend must explicitly declare one computing participant
and worker-safe affinity.

Offline ingress waits for credit and retries only a `NotAccepted` whole packet.
Every accepted packet has one terminal acknowledgement, including no-result,
failure and cancellation. EOF drains all accepted continuations before export.
Task traces record ready/start/finish/commit/discard with causal packet identity
and slot generation. Exact comparison covers every method and declared output
port, status, count, per-port order, payload, coordinates, signal time and lineage.
Different branches may arrive at different wall times without changing their
signal identity. Controlled rendezvous tests establish dispatch and dependency
correctness. Natural kernel intervals and per-worker CPU evidence are collected
separately; a rendezvous is never counted as a speedup or simultaneous CPU work.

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

`--comparison-dispatch-timing` adds a bounded observer to worker-mode capacity
runs. It records elapsed time in coordinator submit and commit calls separately,
including scheduling overhead and preemption. It also matches each worker
start to the corresponding task-ready event and reports the latency count,
total and maximum. The peak of started work awaiting finish describes worker
occupancy. These elapsed measurements differ from CPU-time measurements.
Compare matched 1, 2 and 4 worker runs on identical input and graph. Use
capacity runs with the observer disabled for whole-graph speedup and a separate
full measurement to verify output parity. The capacity artifact includes
scheduler admission, terminal, drop and prepared storage counters in either
capacity mode.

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
The headless project's `prepared_stages` lists the applied executable plan for
`prepared_stage_graph_revision`. Each stage reports its `origin`. For a
generated metadata literal, `metadata_output` identifies the declared output it
replaces. Routing aliases have no executable stage. `node_stats` contains actual counters.
`counters_current` indicates whether the owner could sample a stage on that
turn. Busy stages retain the last real sample from the applied graph revision.
`--project-roundtrip-only` runs the same project and inventory checks with a
short input. The normal CLI suite retains the full packet and clock sweep.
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
