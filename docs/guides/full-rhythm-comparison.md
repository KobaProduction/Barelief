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

For an instrumented `--full-comparison` run, `--comparison-capture-selected`
uses the existing family and variant as an exact catalog identity and reserves
history for that method only. The full graph, catalog, and graph-wide source,
error, and invocation measurements remain. Per-method payloads and failure
attribution cover the recorded method, identified by `profile.stream_capture`.
The resulting process measurements still include all graph methods.

For a bounded run of just Aubio frequency content and BTrack positive complex
difference, add `--comparison-aubio-btrack-pair` to `--full-comparison`.
The runner prepares their shared PCM frontend and compact observer. Both method
streams appear in the report. WAV input still uses the original sample rate and
the same `--comparison-max-seconds` prefix limit.

```powershell
rhythm_reference_runner.exe --full-comparison --comparison-aubio-btrack-pair --input recording.wav --comparison-max-seconds 52 --output fresh-pair
```

The report records `execution_scope: aubio-btrack-pair` and the effective
`aubio_acf_arm`. The pair defaults to due-only Aubio autocorrelation for a
480-frame context updated every 12 frames. It uses the same full calculation
at an update and when it cannot prove that skipping a calculation is safe.
Other supported context geometries keep the external per-window calculation.
Use `--comparison-aubio-acf-every-window` to select that calculation explicitly
in the pair. Both choices keep all fourteen Context outputs.

Capacity runs, catalog requests, single-stream capture and the Librosa
configuration option require their own invocation.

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
The source acceptance ledger records the owner clock after it retains the RAW
packet and registers its ticket, before dispatch. A selected output's
`trigger_pcm_acceptance_monotonic_nanoseconds` is present when its delivery and
source identity match that accepted ticket. This gives the elapsed time from
the triggering packet's admission to that output callback. The report leaves
the field null for an unavailable output or a missing or ambiguous match.
The timestamp applies to the triggering packet and the named endpoint. A
minimum required source prefix and a complete method's availability need
separate evidence.
With `--comparison-aubio-context-timing`, the same recorder retains all 14
outputs of the active frequency-content Aubio context. The analysis-window
marker, the accepted RAW ticket and the context producer invocation establish
which callbacks belong together. The complete callback time is the last time
in that exact set. Unavailable outputs retain their status. Missing,
duplicate, incompatible or truncated evidence leaves the interval unknown.
The report counts excluded callbacks, missing identities and storage truncation.
Routed trigger records identify the actual producer and consumer invocations.
A longest chain over these records is a lower bound that covers routed inputs.
Held values, state and resource ordering, and sink dependencies are outside
this trace.

`--comparison-paced-aubio-receiver` adds an in-process next-beat receiver to
that causal capture for a 48 kHz WAV file. The feeder rechecks the steady clock
after each wake and releases RAW only after reaching the integer ceiling of the
packet's end time from the recorded origin.
The receiver joins available p0, p1 and p6 from the same Aubio invocation.
Four distinct, received, non-silent beat samples produce a separate target
by adding the median of the last three intervals to the latest beat sample.
A source discontinuity invalidates the run's initial time mapping.

The report records result readiness, owner handoff and consumer acceptance
separately. The 170 ms check uses the lower time bound of that target on the
same clock. The report describes this in-process consumer and its declared
file source. streaming forecasts and external consumers retain their own contracts.

`--comparison-paced-btrack-receiver` selects the same paced receiver for the
positive-complex-difference BTrack decision. The beat flag p0 and readiness p8
must come from the same invocation, and the accepted RAW prefix must cover its
whole analysis window. The beat anchor is the exact start of that window.
The same four-anchor rule produces the next target. The two paced receiver
options select separate diagnostics.

For the streaming grid, `rhythm_reference_runner --streaming-btrack-grid off|on`
uses the finite 48 kHz corrected-paced file path with explicit
`--streaming-owner-timing`. Both selections prepare the same streaming and BTrack
graph, including the continuous PCM RMS lane. In the on selection, a fresh
streaming grid with reason `NoAnchor` can accept four BTrack anchors from the same
source and owner clock. The latest accepted PCM must still support the phase.
The streaming tempo, candidate, octave, dynamics and accent evidence keep their
existing producers. Any resulting forecast goes through the normal streaming
cohort publication and receiver lead checks.

`--streaming-btrack-grid absent` uses the same paced streaming file profile, provider
registry and analysis marker without composing the BTrack branch. The runtime report contains prepared graph state,
buffer and scratch requirements that can be compared with the warm modes.
These figures have a different scope from measured process CPU, peak working
set and peak commit.

For the same paced owner route, `--streaming-beat-phase-update`
accepts `auto`, `per-block`, and `hold-and-recalculate`. The default is `per-block`.

On the same paced route, `--streaming-btrack-tempo` adds a separate selected
tempo receipt. It prefers the certified streaming tempo. BTrack can supply the
tempo after its estimator successfully processes a distinct nonzero comb
observation while the admitted PCM still supports it. Each receipt carries
the original readiness and expiry and is qualified again when the receiver
owns the complete streaming cohort. Existing streaming numeric ports and the
BTrack grid selection retain their respective meanings.

Each measured thread reports its OS thread ID and CPU counter delta. The
coordinator spans processing entry through EOF drain. A worker spans its first
task start through its last task finish. Serial compute is part of the
coordinator's interval. Process CPU uses the same two Session snapshots in
capacity, measurement and causal reports. The thread report samples affinity at the first boundary and rounding and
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

Both `capacity.json` and `measurements.json` contain `process_resources` with
schema `rhythm-process-resources.v1`, the measured process ID and platform
providers. CPU uses the existing process kernel-plus-user counter, in exact
decimal nanosecond strings. Missing/decreasing counters have a null delta and
an explicit reason; valid coarse-counter zero remains the string `"0"`.
CPU can exceed wall time when workers run in parallel.

After cold Session/graph/worker/capture preparation, the boundary order is:
memory-before snapshot; steady started; optional causal begin; CPU first;
existing input read/generation, packet allocation, feed/backpressure, graph
work/output delivery and EOF drain; CPU last; steady finished; optional causal
end and stack queries; memory-after snapshot; report encoding and writes.
CPU includes process-wide worker/coordinator work and can include unrelated
threads in this runner. Cold preparation and report encoding/writes are outside
its interval. The fixed boundary-query overhead follows this order and is not
subtracted. Capacity retains disabled operation clocks, output recorders and
task trace arrays. Causal reports reuse these CPU samples instead of resampling.
Run validity still comes from root complete/processing_status/processed_extents
and telemetry scheduler/error/drop/drain receipts; a failed run can have valid
CPU readings without being admissible performance evidence.

Windows memory snapshots use
[GetProcessMemoryInfo](https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getprocessmemoryinfo)
and [PROCESS_MEMORY_COUNTERS_EX](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex).
`working_set_bytes` is current resident memory, `private_commit_bytes` is current
private commitment. `lifetime_peak_working_set_bytes` and
`lifetime_peak_private_commit_bytes` are the corresponding OS process-lifetime
peaks through each snapshot. Lifetime peaks include startup/cold preparation,
and the final snapshot precedes report serialization. They are not peaks
attributable only to processing; do not subtract them or add them to the buffer
ledger. Private commit differs from resident RAM. Unsupported platforms and
failed queries return null fields with explicit reasons.

`graph_peak_ram_complete=false` and `mcu_ram_admissible=null` remain explicit.
These process metrics do not reconstruct graph allocation lifetimes, opaque
backend/allocator overhead, stack high-water, pinned consumer or serialization
temporary peaks, and do not establish an ESP32 SRAM bound. The existing unknown
components in the resource ledger retain their meaning.

`comparison_process_resources_tests` checks literal UInt64 counters above2^53,
zero/missing/decreasing CPU, memory query failures and serialization. The focused
`rhythm_process_resources_cli_tests` runs a matched short measurement/capacity/
causal triplet; each artifact retains actual graph/input/binary identities and
sample extents. It makes no numerical speed, full-J quality or MCU-fit claim.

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
reuses the short full-capture graph for the project roundtrip. It checks the
export schema, per-frame coverage, the shared RFFT, 80 Hz and hop 601 clocks,
and the scheduler trace from the detrended run. One 4096-sample packet run
in the C++ pipeline suite reuses its four-worker numerical comparison to record
Madmom Activation Peaks and check the publication previously lost at observation
396. The fixture uses the same controlled PCM and capture adapter as the CLI.
The C++ suite owns automatic numerical comparisons across packet sizes and
worker budgets, including the long snapshot regression.

`--packet-equivalence-only` and `--ready-pilot` select the complete CLI packet
and worker comparisons for focused diagnosis. Optional `--capacity` adds the
distinct capacity scenario against a matching instrumented run.
The headless project's `prepared_stages` lists the applied executable plan for
`prepared_stage_graph_revision`. Each stage reports its `origin`. For a
generated metadata literal, `metadata_output` identifies the declared output it
replaces. Routing aliases have no executable stage. `node_stats` contains actual counters.
`counters_current` indicates whether the owner could sample a stage on that
turn. Busy stages retain the last real sample from the applied graph revision.
`--project-roundtrip-only` runs the same project and inventory checks with a
short input or a supplied export.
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
