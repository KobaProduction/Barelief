# MIR source equivalence

The archive-backed audit compares explicitly named source cases using the
frozen comparison policies, typed operands, original processes and current
observer binaries. It requires a local evidence directory and NumPy in the
audit Python environment. An optional comparison PDF requires Matplotlib.
The runners and archived source libraries are test dependencies.

Configure the project with `BUILD_TESTING=ON` and the optional MIR profile.
For archive-backed CTest registration, pass `MIR_EQUIVALENCE_ORACLE_ROOT`
(the directory containing the retained original archives, the F proof
package, `mir-f-classical-public-gap-v1` and `mir-e-stage-parity-v1`) and `MIR_EQUIVALENCE_SNAPSHOT` (the full current source and
observer snapshot). The audit compares the snapshot's raw source hashes with
the active checkout before and after each cohort. The locked snapshot's
immediate manifest and each executed observer are rechecked per invocation.
Build `mir_reference_inspect` alongside the typed observers for the two stage
cohorts. Results use a fresh
directory per invocation under the build tree.

The registered audit cohorts exercise the classical, Essentia,
Silvet/Chordino, librosa and libfmp observers and the offline CQT-to-template
composition. The two stage cohorts use the same public typed CBOR CLI;
Silvet's prior placeholders point to the registered stage replacements.
A named BLOCKED row records a missing/undefined original or a
proof that could not be validated; it never counts as equivalence and
makes the strict cohort exit nonzero.

The `mir_equivalence_essentia_pyin` CTest uses the independently built
`mir-essentia-pyin-corrected-reference-v1` archive. Its cases bind the pinned
Essentia source revision and exact test-only patch. The precise branch clips
the overflowing end of the centered window. The fast branch uses a bounded
half-frame window and normalized inverse FFT in the correlation. Both
branches guard the prior index before accessing it. Untouched upstream
FrameCutter, probabilistic pipeline and HMM produce the composed reference.
The unchanged unsafe revision has no accepted numerical capture for these
public methods.
The additive archive `mir-essentia-pyin-corrected-reference-v2` covers omitted
settings and repeated processing, reset, recreation and transport close.

The additional Essentia cohorts use the `mir-essentia-klapuri-frame-noise-reference-v1`
archive. Klapuri uses an independent source build with corrected DC and
pointer indexing. It compares the ordered pitches of each active frame.
The FrameCutter noise test uses two injected clock values in separately
linked 64-bit MinGW test observers. Both production algorithms still seed
through their original clock calls and use the original random distribution.
Build `mir_essentia_noise_observer` for this optional test alongside the
regular observer. The test compares exact source samples, then checks reset
and recreation using the observed random stream. An unwrapped Registry
observer checks the actual clock path for shape, finite amplitude and
nonzero noise.

To rerun named failing fixtures, pass `--case <id>` once per selected case.
Pass an explicit fresh `--output <directory>` to preserve the first receipt.
For ordered LibXtract observations, the runner executes the whole sealed
source call order once even when reporting only one named comparison. This
preserves original object and wavelet state between calls.
For a standalone invocation whose fixture lacks a cohort name, pass
`--cohort <name>` along with the explicit manifest.

`SourceStage` compares the existing local test observer with an independent
original result. `SourceStageAndPreparedGraph` additionally sends the exact
same original PCM or polar operands through the installed prepared operation
in `GraphExecutor`. An old source result may expose fewer output ports than
the current operation. For example, an archived Aubio onset capture contains
the fractional position, while the actual graph sidecar also captures the
typed threshold, descriptor and time fields. The live pinned Aubio oracle
compares the complete continuing-session onset results separately.

The runtime `mir_classical_graph_prepared_routes` scenario drives the entire
prepared catalogue against the cold public Registry on the same typed test
frames. It checks port order, clock and origin, partial two-input arrival,
source reconstruction and no allocations on the graph processing path.
Because both paths use the port, this is adapter and lifecycle evidence.
The optional `--plots` flag charts observed comparison errors and mismatches.
Qt palette and renderer evidence is a separate UI scenario.

## Public variant matrix

`mir_public_variant_matrix` enumerates the running public Registry and the
active CTest commands. It checks the reviewed IDs, typed execution modes,
prepared membership, source declarations, and named case manifests against
the lock files in this directory. A change to a declaration or registration
requires a corresponding inventory review. The gate does not execute the
listed comparisons.

The per-family `variant_inventory.json` files describe the supported
behavioral classes and their mandatory cases. Add a case when a setting
changes a numerical path, output contract or source lifecycle. Select
representative values for continuous controls and describe any evidenced
equivalent aliases. A result records the applicable source mode, backend,
port fields and actual receipt. Passing one required fixture does not close
other fixtures in the same variant row.

The matrix exporter accepts exact snapshot and result bindings with
`--receipts`. It writes `matrix.json` and `matrix.md` from the same rows.
`--require-numerical` exits nonzero while any declared row lacks a complete
passing observation. Test presence, matching CTest registration and pinned
numerical evidence appear in separate columns. The exact source-error class
is the expected result for deliberately rejected inputs.

The focused `mir_aubio_original_prepared_routes` test compares actual
GraphExecutor and Registry outputs against the same pinned Aubio calls.
`mir_equivalence_graph_stages` checks the independently captured peakpicker
and Silvet compressor inputs through installed prepared operations. The
compressor graph processes fixed one-sample frames and reconstructs the
original variable-size block waveform and its start gain at the original
boundaries. The archived original request supplies the complete signal and
reset sequence.
