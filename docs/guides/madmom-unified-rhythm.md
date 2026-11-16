# Classical madmom on the shared rhythm frontend

`core_app/numeric_madmom_unified_graph.h` composes the existing portable classical
kernels. `madmom_unified::append(builder, frontend_ports, profile, config, first_id)`
consumes explicit shared outputs; it does not inspect ancestry or create a PCM
transform. `make()` creates the external mono source and shared frontend, then
appends all branches. `example()` adds ordinary views. IDs `first_id..first_id+255`
are reserved; default base is 20000. The legacy `numeric_madmom_reference_graph`
recipes remain separate regression fixtures with their original 200 Hz geometry.

The default shared profile is Speex Q15 quality5 -> 36000 Hz -> periodic Hann4096
-> hop600, or 60 complete spectral frames per second. There is exactly one PCM
`RealFourier`. All branches execute sequentially through the existing
`PreparedGraph`/`GraphExecutor`. No neural model, weights, playback, MCU, runtime
suspension, selector or downbeat policy is part of this composition.

## Features and clocks

The logarithmic bank has 24 bands per octave, minimum30 Hz and maximum17000 Hz
(clamped to actual Nyquist). Its explicit input frequencies are bins1..N/2,
including Nyquist and excluding DC. Weights are constructed directly for that
geometry; no old 48000/2048 bank or shifted array is reused. Projection groups
contain at most32 bands (16 at N4096, respecting the32768-value
parameter-array bound) and concatenate before `log10(1+magnitude)`. The same
logarithmic feature rows feed the shared SuperFlux evidence and the corresponding
spectral variants. No Billboard correction enters this path.

`append` checks `rhythm_frontend::matches_profile` before graph mutation: Fs,
N, hop, window, periodicity and the declared frontend endpoints must match.
Family history and refresh cadence remain independent settings.

SuperFlux uses the existing per-frame `OnsetStrength` maximum-frequency difference
and `FeatureAggregate` sum. Its difference lag is computed from the actual window
coefficients, periodicity and hop at prepare time. Every full spectral frame
reaches that detector; no refresh stride discards detector input. A 10-second
history retains600 rows by default, independently of the compact observer's512.
`Profile::grid_refresh_seconds=.2` publishes one revisable snapshot every12 frames.

`Config` exposes history/minimum-context seconds, tempo ranges, band density and
frequency bounds, activation smoothing seconds, histogram smoothing seconds,
look-ahead seconds/look-aside, CRF interval sigma/candidate count, comb alpha and
peak threshold/pre/post maximum seconds and phase-mask temporal seconds.
The former3-frame/200Hz phase mask becomes one frame at60Hz for its15ms
context, rather than silently expanding to50ms. Durations convert using actual Fs/hop.
Histogram interval limits derive from `floor(60*fps/max_bpm)` and
`ceil(60*fps/min_bpm)` using the shared kernel query. The original253/551-bin
constants do not appear in the adapted composition. Histogram smoothing converts
its duration to a minimum one-bin width; the backend's existing rounded/truncated
activation-window rules remain authoritative.

## Outputs

`Ports` names the band/log features, streaming SuperFlux, one time-by-one
activation history, its scalar-vector snapshot view, activation peaks,
Fixed/Local/CRF and both tempo analyses. Peaks consume the same matrix snapshot
from which `MatrixTranspose`/`MatrixRow` derive the scalar vector; a second
activation history or cadence snapshot is not computed. Explicit time axes
are retained through these ordinary prepared shape operations.
All existing operation output ports remain public; a `Port` identifies port0,
and ports1 onward on that node expose the diagnostics.

| Branch | Diagnostic outputs |
| --- | --- |
| Fixed / Local | port0 local beat seconds, port1 local frame positions, port2 interval histogram |
| CRF | local beat seconds, frame positions, trial intervals, normalized trial scores, tempo candidates |
| Comb / ACF TempoAnalysis | candidate BPM/strength matrix, raw histogram, interval coordinates, smoothed histogram |
| ActivationPeakMatrix | local frame positions and independent activation-channel indices |

The optional `spectral_variants` flag defaults true and creates **all twelve**
already ported `SpectralNovelty` modes. Its array index is the existing method enum:

| Index | Method | Explicit feature input |
| --- | --- | --- |
| 0 | HighFrequencyContent | full raw magnitude |
| 1 | SquaredDifference | log bands |
| 2 | PositiveDifference | log bands |
| 3 | MaximumDifference (SuperFlux) | log bands |
| 4 | PhaseMaskedDifference (ComplexFlux) | log bands + full raw phase + explicit filter supports |
| 5 | ModifiedKullbackLeibler | log bands |
| 6 | PhaseDeviation | full raw magnitude/phase |
| 7 | WeightedPhaseDeviation | full raw magnitude/phase |
| 8 | NormalizedWeightedPhaseDeviation | full raw magnitude/phase |
| 9 | ComplexDifference | full raw magnitude/phase |
| 10 | RectifiedComplexDifference | full raw magnitude/phase |
| 11 | AlignedDifference | log bands |

Each exposes port0 snapshot rows (AlignedDifference retains its feature vector),
port1 current final-row differences, port2 phase mask, port3 alignment correlations
and port4 alignment offset. Non-applicable or lag-only diagnostics are available
empty arrays; the offset remains a scalar. Phase/feature histories collect all
analysis rows. These twelve algorithms operate on complete revisable snapshots,
including their explicit temporal boundaries, rather than committing live events.
They share one feature history, one phase history and one full magnitude history.

The full raw phase comes from the **unshifted** shared RFFT. ComplexFlux's group
delay therefore uses explicit `phase_step=pi` to compensate for the missing circular-shift ramp.
The existing circular-shift port uses zero and retains that actual default in
the kernel/descriptor.
This changes the numerical phase-mask convention, not timestamps, and requires no
second FFT or modification of the common phase output. Tests compare circular
phase+zero with unshifted phase+pi, and include an unshifted+zero counterexample.

## Revisable results and availability

Event seconds/indices are local to the corresponding materialized snapshot.
They are not irreversible live beats. Capture its actual explicit time coordinates
synchronously from `Ports::snapshot` and use shared
`rhythm_frontend::snapshot_extent` from `numeric_snapshot_extent.h`. Pair it with
the snapshot's complete provenance (epoch, producer_epoch, sequence, generation,
graph revision); sequence outputs intentionally do not pretend to carry PCM
sample intervals. Spectral variants use the corresponding materialized feature
snapshot at the same refresh. Do not infer origin from a full-capacity buffer or
from the latest frame timestamp.

`t_event = origin_seconds + local_seconds` (or index*hop/Fs). The activation
grid labels analysis-window starts; this composition does not silently shift
estimates to the window center or claim sample-accurate physical pulse timing.
`t_observation` is the latest analyzed window start; the snapshot's frame grid
ends one hop later. `processed_until_seconds` includes that window's complete N
samples. `t_available` is the actual processed input boundary recorded by the
caller at delivery; batching and Speex content delay can make it later. The
nominal `FrameStamp::latency_seconds` is content delay, not wall delivery time.

Before `minimum_history_seconds` (default1) each tracking/tempo output is an
available empty payload with successful runtime status: semantically `no_result`,
not unsupported or failed. For Fixed/Local, an all-zero activation snapshot also
returns empty outputs rather than a fabricated periodic beat grid, including the
valid `minimum_history_seconds=0` setting. Zero disables the requested warmup; it
does not manufacture timing evidence from silence. With positive evidence, Fixed
tracking can still lack enough smoothed rows to search the interval actually
selected by its histogram. That case successfully publishes empty events and
positions with the current histogram diagnostic; it does not raise the configured
minimum or alter Local tracking's padded search. Invalid evidence, tempo bounds
and out-of-range explicit periods remain errors. Activation values are validated
as finite and nonnegative for Fixed, Local and CRF before checking requested
warmup; a short invalid
snapshot is an error even when it has not reached that context. Unavailable input
retains its separate unavailable status. TempoAnalysis retains its existing
signed-finite input domain; this tracking validation does not apply to it. CRF and tempo
retain their existing no-tempo diagnostics; their NaN BPM/zero-strength sentinel
is not a tempo result. Candidate strengths and CRF scores are raw algorithm
confidence measures, not probabilities.

Short PCM/EOF produces no incomplete frame and does not force a final grid
refresh. An explicit `advance_unavailable_source` call on known source clocks
uses the shared runtime's typed-zero fallback and can complete a partial
window. It advances local continuity without committing provider sequence or
retiring its epoch; later actual provider recovery remains independently
validated. This is explicit local substitution, not received PCM evidence. Gap/producer-epoch changes clear frame/history context through the shared
runtime; the first new snapshot has only new rows. The compact512x96 UInt8
observer can be appended independently, with Billboard confined to that observer.

## Resources and evidence

History dimensions, filter weights, kernels and all diagnostic capacities are
prepared cold. Family history is bounded at65536 frames and projection at64
groups; unsupported resource geometry is rejected during cold construction. Per-frame/snapshot processing does not grow C++ containers. Each
raw full-spectrum history has `ceil(seconds*Fs/hop)*(N/2+1)` Float32 values plus
coordinates; snapshots materialize bounded copies at refresh. Full-history phase
and novelty processing has a measurable CPU/memory cost. No15 ms deadline is
promised. The test prints measured maximum ingress execution time for the full
composition, including callback observation, on the current host.

`madmom_unified_pipeline_tests` exercises default36k/4096/600 and an alternative
32k/2048/400 profile; known120 BPM changing-tone bursts; all branches/diagnostics;
packet/prefix equivalence including noninteger36000/601 frame rate and shared
history rollover; source48k resampling; typed-zero unavailable completion,
consecutive fallback, warm recovery, retired-provider and empty-epoch lineage; short startup/EOF, silence, gaps,
producer epochs; one PCM FFT and bounded prepared C++ allocations. Legacy madmom
precision/reference tests remain registered independently. Author results are
implementation evidence; independent integration review and the final full suite
remain separate gates.
