# Rhythm corpora and exported measurements

`tools/rhythm/corpus_manifest.py` inventories local recordings read-only and
normalizes reference labels for the evaluator. `evaluate_corpus.py` consumes
versioned exports without launching a recognizer, importing original research
libraries, or creating a graph executor. Reference paths never enter an analyzer.
The Python metric API is exported by `tools/rhythm/measurement/__init__.py`.
The optional MIDI adapter uses the existing pinned `mido` requirements; the
measurement evaluator and its synthetic fixture need only the standard library.

## Local inventory and provenance

Use `corpus_config.example.json` as a portable inventory configuration. Bind its
`gmd` and `musicnet` aliases through repeated `--root alias=local-directory`
arguments. Configurations and generated manifests contain aliases and relative
asset paths, never installed machine paths. The CLI's `inventory --config ...
--root ... --out ...` reads available files and computes local member SHA256.
An output file must be new; existing reports are preserved.

The manifest records the actual WAV/MIDI/CSV payloads, header geometry (including
MusicNet IEEE-float WAV), dataset split, source identity, use role, metadata hash,
protocol hashes, origin-manifest hashes, licenses and sources. Full `info.csv`
rows without a local audio file are excluded. Absent optional datasets are
reported as unavailable. Local hashes do not assert verification of a complete
upstream archive. Identical source identities must have identical audio; aliases
with the same audio SHA256 form one track. Reference conflicts fail inventory.
Cross-adapter or otherwise incompatible typed reference semantics/policies also
fail, including through unlabeled aliases; byte-identical audio does not prove
equivalent interpretations. A compatible alias with labels is selected ahead
of an unlabeled alias, and all alias semantics/policies remain in provenance.
Conflicting use roles quarantine the entire duplicate component, preventing a
development alias from exposing a test recording to tuning.

GMD development requires membership in the frozen protocol's
`initial_development_ids`, `split=train`, and a nonreserved performer. Candidate
pool membership alone does not grant development access. Existing observed test
regressions retain `regression_observed`; other payloads remain quarantined or
holdout according to the supplied protocol. MusicNet train/test remains separate;
train is an additional note-onset stress corpus. The manifest inventories labels
without analyzing their musical content. Selecting development data must use
`use=development`, never infer a role from a directory name or available score.

`normalize --manifest ... --track-id ... --root ... --out ...` rechecks audio and
annotation hashes before reading labels. `--duration-s` supplies an explicitly
decoded duration for compressed audio whose duration is unavailable from a WAV
header. The command produces `rhythm-groundtruth.v1`, with `track_id`,
`provenance.semantics`, and `epochs` containing `epoch`, `start_s`, `end_s`,
`onsets_s`, `beats_s`, optional `onsets_extent_s`/`beats_extent_s` valid reference
ranges (half-open at the end), and `tempo` segments (`start_s`, `end_s`, `bpm`). `null`
means unavailable; `[]` means a provided reference containing no events.

GMD note labels are unique simultaneous MIDI note-on attack times. An explicit
MIDI tempo map is retained. Without a clock-grid policy there is no beat
reference. The example configuration explicitly selects the separate
`gmd_midi_clock_grid.v1` reference adapter described below. MusicNet
`start_time`/`end_time` are original 44100 Hz sample positions; note-onsets at the
same sample are one attack. Neither `start_beat` nor `end_beat` is used to infer
perceived beats. In particular, `end_beat` is not assumed to be an absolute beat
boundary. Missing annotations/optional MIDI support remain unavailable.

### GMD clock-grid reference and its limits

The publisher documents performances against a click and MIDI/audio aligned
within 2 ms. This supports a **declared MIDI-clock/tactus reference**, not an
independent perceptual annotation. The portable example's `gmd_clock_reference`
policy specifies `phase_origin=midi_tick_zero`, `midi_tick0_audio_s=0`,
`beat_unit=metronome_click`, `alignment_basis=publisher_aligned_midi_audio`,
`alignment_tolerance_s=0.002`, and an explicit `review_basis`. Per-dataset
`beat_reference` can override this policy. Absence of a policy leaves beats
unavailable. Declaring an alignment tolerance tighter than the publisher's
2 ms bound is rejected. No waveform alignment or recognition test is implied.

The adapter requires synchronous PPQ MIDI, explicit tempo and time-signature/
click metadata at tick zero, positive tempo, a usable time-signature encoding,
and consistency with the GMD row's initial BPM and signature. It integrates the
actual tempo map in ticks; tempo changes never restart grid phase. A metronome
click spans `PPQ * clocks_per_click / 24` ticks. Thus 6/8 with click36 produces
dotted-quarter clicks; explicit `quarter_note` uses PPQ ticks instead. Reference
tempo uses the selected grid unit per minute, with the original quarter-note
tempo map retained in provenance. Signature/click changes must lie on the
preceding click grid; an ambiguous off-grid change remains unavailable.

`midi_tick0_audio_s` maps MIDI tick zero to audio seconds; it is a declared
alignment/phase assumption and never estimated from the first note. Silent
positions still belong to the clock grid. The valid beat span is the intersection
of the MIDI timeline and actual WAV extent, half-open at EOF. No tail beyond
MIDI end or audio EOF is invented. A provided WAV duration must match its verified
header; changed audio/MIDI hashes or header geometry reject normalization.
Each normalized reference records PPQ, MIDI end tick, complete tempo/signature/
click maps, valid span, input/annotation hashes, selected unit, alignment basis,
and `perceptual_annotation=false`. Failure to establish origin/unit leaves beats
null with a concrete reason. MusicNet remains note-onset/stress only.

For local MIDI work use an environment containing the pinned `mido==1.3.3`
from `tools/rhythm/requirements.txt`. Optional-MIDI unit cases explicitly skip
when that dependency is absent; actual GMD reference validation requires it.

## Additional adapters

[ARTBeaT](https://audiolabs-erlangen.de/resources/MIR/2024-ARTBeaT) provides 25
short rhythmic challenges, including tempo changes and metric ambiguity, under
CC BY 4.0. Add `{"adapter":"artbeat","root_id":"artbeat","use":"quarantine"}`
and bind a separately obtained local dataset root. The adapter finds
`{ID}_ARTBeaT_*.wav`; it never downloads the archive. Website algorithm output,
individual taps and averaged user KDE are different evidence and are not
silently promoted to groundtruth. An optional local `references.csv` has columns
`audio_filename,kind,path,provenance`. `kind` must be `groundtruth_json`; `path`
points to a reviewed `rhythm-groundtruth.v1` binding both `track_id=artbeat:ID`
and `provenance.audio_sha256`. The provenance column must explain the reference
source/derivation. Without such a reviewed reference the audio is usable as a
stress input, with quality metrics unavailable. Dataset filenames/descriptions
do not supply tempo change times automatically.

[GiantSteps Tempo](https://github.com/GiantSteps/giantsteps-tempo-dataset)
provides global tempo annotations for electronic music previews. Add
`{"adapter":"giantsteps","root_id":"giantsteps","annotation_version":"annotations_v2"}`.
The adapter finds local audio in `audio/` and exact matching
`annotations_v2/tempo/<audio-stem>.bpm` files. `annotations` explicitly selects the
older revision; these versions must not be mixed. The official v2 README marks
three zero-valued annotations as absent tempo; zero is unavailable, not 0 BPM.
These annotations provide neither beat nor onset labels. Audio availability and
rights are separate from annotation availability; the adapter does not invoke
download/conversion scripts. Both adapters are exercised with tiny local files,
so network access and external audio are not prerequisites for validation.

Primary MusicNet provenance is the [official Zenodo record](https://zenodo.org/records/5120004).
GMD provenance and split semantics are documented by the
[dataset publisher](https://magenta.tensorflow.org/datasets/groove).

## Measurement envelope for the common CLI

The public boundary is JSON `schema="rhythm-measurements.v1"`. It describes one
track/run and every requested family/variant, including unsupported or explicitly
disabled variants. A requested variant must not disappear silently. This is an
export boundary, not a new DSP wire type. The future common CLI produces it;
the evaluator never supplies reference labels to that CLI.

Required top-level fields:

| Field | Meaning |
| --- | --- |
| `run_id`, `track_id` | Run identity and exact corpus/fixture track identity |
| `input_sha256` | Required when the separate reference binds an audio SHA256 (all corpus-normalized references); hash the actual input file |
| `configuration_id` | Stable configuration/graph identity, preferably content hash |
| `configuration` | Optional actual configuration object, used to validate semantic identity when supplied |
| `profile` | `id`, `sample_rate_hz`, `fft_size`, `hop_samples`, `window`, `resampler`; actual executed values |
| `processed_extents` | Unique epochs with `epoch,start_s,end_s,intended_end_s`; `end_s` is processed audio extent, never invented EOF padding |
| `streams` | Declared family/variant observations and output capabilities |
| `timings` | Recorded stage samples, or `null` when unavailable |
| `prepared_buffers` | Recorded owned/borrowed buffer descriptions, or `null` |

The unified profile declares the actually executed SpeexQ15 quality5,
36000 Hz, periodic Hann 4096 and constant 600-sample hop (60 Hz). Other exported
profiles retain their actual geometry; old rational-hop replay metadata must not
be relabeled as this profile. Extra profile fields may describe rational hop or
other measured parameters. `profile.id` must change when its semantics change.

Each stream has `family`, `variant`, `declared_status` (`supported`, `unsupported`,
`config_disabled`), `tempo_supported` (boolean), `event_policy` for both `onsets`
and `beats`, and `frames`. Unsupported/disabled variants require `reason` and
no frames. Event policy is `incremental`, `latest_snapshot`, or `unsupported`.
An onset-only method declares `tempo_supported=false`; missing BPM is then
unavailable, rather than a failed tempo answer.

Frames carry nonnegative `epoch,sequence`, monotone sequence and times within
their epoch, `t_obs_s`, `t_available_s`, `status`, optional positive `bpm`, optional
`confidence`, and nullable `onsets`/`beats` arrays. All times are seconds in the
input audio timeline. `t_obs_s` is the current analysis reference time.
`t_available_s` is the processed-audio boundary at which the observation can
be read in stream order. It must be no earlier than observation and within the
processed epoch. FullComparison also exports `t_observation_ready_s` before
stream-order and held-result dependencies are applied, and `t_publication_available_s`
for the actual PCM frontier of its current or held publication. When independent
ports finish out of order, this frontier and each event's explicit availability
keep their original times. Confidence, when supplied, is
`{"value":finite_number,"meaning":"method-specific explanation"}`. Raw scores
are preserved without rescaling or interpreting them as probabilities.

Status semantics:

| Status | Meaning |
| --- | --- |
| `available` | Successful output; an empty event array is valid silence/no event |
| `no_result` | Algorithm ran successfully but has no usable tempo/path yet; BPM null |
| `unavailable` | No valid ingress/output; BPM null, event arrays null |
| `error` | Failed processing; nonempty `reason`, BPM null, event arrays null |

An event has stable `event_id` and absolute `t_event_s`. Optional `t_obs_s` and
`t_available_s` inherit the publication frame if omitted. Its musical/attack time
can precede the current observation due to backtracking or DP. Exporters convert
relative positions using an explicit snapshot origin before writing `t_event_s`;
an optional `snapshot_origin_s` can retain that provenance. Predictions are never
matched across epochs, even when times or IDs repeat.

The FullComparison exporter preserves detections that backtrack to the same
coordinate. Within each publication, the first occurrence keeps its coordinate
ID. Later occurrences use `/occurrence/2`, `/occurrence/3` and so on at that
coordinate. This preserves the order, time and number of detections, regardless
of the placement of events at other coordinates in a revised snapshot.

With `incremental`, repeated `(epoch,event_id)` retains its first recorded
availability and must retain the identical event time; distinct IDs at the same
time count as distinct predictions and can be false positives. With
`latest_snapshot`, the last successful published list replaces the earlier path
within each epoch. That frame must declare `snapshot_extent_s=[start,end]`, and
all snapshot events must lie inside it. Evaluation uses only that explicit
snapshot range, rather than interpreting a rolling eight-second path as an
entire recording. A successful empty snapshot replaces an earlier nonempty path.

Timing rows have `epoch,sequence,stage_id,scope,kind,cost_us` and nullable
`family,variant`. `scope` is `shared_frontend`, `family`, or `graph`; only `family`
scope names a family/variant. Physical stages use `kind=self` or `inclusive`.
The `graph` scope accepts `kernel_elapsed_sum` only for `stage_id=analysis-frame`,
the measured sum of kernel intervals associated with one analysis frame. This
aggregate has a separate distribution and is excluded from per-stage self totals.
Each stage/kind is charged once
per physical frame; duplicate keys fail validation. Shared frontend cost is
recorded once outside the families. Inclusive samples are summarized separately
and never added to self cost. Recorded self samples are summed per epoch/frame;
the report labels this as coverage of recorded stages, never inferred full cost.

Prepared buffers carry unique `buffer_id`, nonnegative `bytes`, boolean `owned`,
`scope`, and nullable `family,variant`. The total counts owned storage once.
Borrowed views are listed and excluded from ownership totals. These quantities
describe prepared buffers, not peak process RSS or allocator overhead.

## Evaluation and fixtures

`evaluate_corpus.py evaluate` takes repeated `--measurement` and `--reference`
paths and one fresh `--out`. It records content hashes of the inputs and evaluator
implementation. `--event-tolerance-s` defaults to 0.070. The independent
`--tempo-tolerance-bpm` option defaults to 2 BPM, inclusive, for the nominal
and each octave target. Set it to 0 for an exact match. Use
`--bpm-relative-tolerance 0.02` instead to reproduce the earlier 2% protocol.
`--warmup-s` excludes an
explicit prefix from scored events/tempo accuracy; startup measurements still
begin at each segment start. No threshold is tuned from test labels.
When reference provenance binds an audio hash, an absent or different measured
`input_sha256` rejects evaluation even if track names agree.

Beat/onset F1 uses the existing maximum monotone one-to-one matcher (maximum
cardinality followed by minimum total absolute timing error). It reports event
time error, observation versus event time, availability versus event time and
availability versus matched reference separately. An absent reference or output
is unavailable. Successful empty predictions against nonempty labels score zero.
Empty reference and prediction have undefined F1, not perfect accuracy. The
existing matcher uses quadratic offline workspace; no real-time throughput claim
is made for label evaluation.

BPM accuracy is conditioned on answered frames; answer coverage separately uses
all eligible recorded frames. Strict accuracy, octave-tolerant accuracy (factors
0.5, 1, 2), and half/double errors remain distinct. Reference tempo is selected
at observation time, never at a later publication boundary. Startup/relock is
the first continuous run of strict correct answers lasting `--lock-hold-s`
(default 1 second of observation time). Sequence gaps and observation gaps above
`--lock-max-gap-s` (default 0.1 seconds) restart the run, so sparse snapshots cannot
imply an unobserved sustained lock. The report gives both observation and
actual availability of confirmation. Insufficient context stays unavailable.
This measures the recorded answer stream; it does not infer unrecorded frames.

Timing distributions report p50/p95/p99/max and counts strictly greater than
15000 microseconds. Track reports retain epochs and family/variant separation.
Summaries group configuration/profile/family/variant, first average repeated runs
within one track, then average tracks. Dependent analysis frames and repeated runs
are not treated as independent songs. Processed/intended extent coverage remains
visible alongside scores; missing EOF audio is not extrapolated.
Before aggregation, a profile ID must map to one full profile object (including
geometry/window/resampler), and a configuration ID must map to one profile,
capability/stream contract, and optional actual configuration object. Collisions
reject the complete evaluation before an output file is created. Different
metric protocols also reject aggregation. Repeated runs of a track must agree
on input hash and full normalized reference identity, including labels/ranges.
Distinct typed reference interpretations form explicit `reference_semantics`
comparison cohorts instead of being averaged together. Recorded dataset split
and use role also form separate `reference_partition` cohorts. Summary identities hash
the actual declared objects; opaque IDs alone cannot establish equivalence.

`make_measurement_fixture.py --out <new-directory>` writes the existing eight
changing-tone synthetic signal with controlled attacks, a 120→90 tempo change,
an exact silent interval, an epoch boundary, and finite EOF. It also writes
clearly marked fabricated measurements and separate groundtruth. Running the
evaluator on these files proves serialization/metric behavior, not recognition
quality, DSP execution, resampler quality, or processing speed. There is no audio
playback. `tests/rhythm_corpus_measurement_tests.py` runs this actual CLI path and
the adapter/metric edge cases. Full integration validation remains separate.

For existing CSV, `evaluate_corpus.py import-csv --mapping ... --directory ...
--out ...` accepts `rhythm-csv-map.v1`. Each table declares a relative path,
`kind` (`frame`, `onset`, `beat`, `timing`), optional exact `where` filters, and
explicit field mappings. A mapping uses `column`, `constant`, or `row_index`
(optional ID `prefix`), with `type` (`string`, `float`, `int`, `bool`, `json`),
optional numeric `scale`, and optional explicit `values` translation. Frames
must precede event tables; events join a declared family/variant/epoch/sequence.
Successful no-event frame arrays must be explicitly mapped to JSON `[]`.

`replay_observations_map.example.json` maps the actual legacy
`observations.csv`/`events.csv` headers. Replace its recorded identities, profile,
and extents before use. Its channel0 filter avoids charging the detector's
repeated per-channel `process_us` more than once. It imports recorded onset
events, not beats or BPM, and leaves unavailable memory measurements null.
