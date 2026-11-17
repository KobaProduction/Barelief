# Native MIR interfaces

`mir_native_runtime` provides synchronous, allocating native-reference execution. A factory describes its input/output schema for a kind and its settings; a registry opens a session with that same qualified schema. The session validates value types and tensor dimensions before invoking the processor. Use explicit EOF to finish a source algorithm. Native reset delegates to the algorithm; recreating a processor constructs fresh source state. These operations can have different source semantics.

`Value` preserves native scalar, vector, matrix and dense tensor types. Its 29 alternatives include Float32/64, complex64/128, signed Int32/64, UInt32, Boolean, UTF-8, None, ragged rows and event groups. Dense tensors retain shape and row-major storage; axes describe the corresponding output coordinates. Ragged matrices retain each row length. No common conversion flattens an output or silently changes its precision. The runtime `Value` wrapper supports standard variant access and visitation while avoiding GCC 13.1 excessive constant evaluation for late alternatives.

`EventGroups` keeps source group numbers, including the distinction between an absent group and a present empty group. Each feature independently stores timestamp and duration presence flags, signed seconds/nanoseconds, Float32 values and a label. Presence is authoritative: zero times, empty values and empty labels remain valid source values. Source-family adapters retain source time normalization and decide when timestamps or durations exist.

The common Settings accessors perform exact type lookup and explicit scalar conversion. Float32, Float64, Int32 and Int64 can become a double scalar; IEEE values remain observable. Signed integer lookup accepts Int32/64, and optional scalar lookup distinguishes None. Source defaults, numeric ranges and algorithm-specific validation belong to the family factory. The common layer does not impose a blanket finite-value restriction.

`mir_reference_ports::NativeFourierService` is the cold general Fourier interface. It accepts native Float32/64 real and complex data at arbitrary positive lengths. Inverse real transforms take the original length explicitly. Backward normalization leaves the forward transform unscaled and scales inverse output by 1/N; Forward scales forward output by 1/N; Ortho scales both directions by 1/sqrt(N). The desktop implementation reuses pinned local PocketFFT. This cold interface makes no allocation-free execution guarantee.

Prepared DSP stages have separate resource and lifecycle contracts. Compatible state transfer requires matching input geometry, windows, clock/lifecycle and numerical backend profile. Profile identity compares a stable owned profile identifier rather than a factory address. Different sufficient caller resource limits can remain compatible. Incompatible transfer rejects atomically without allocating or partially changing the destination. Source IEEE routes are explicit; existing strict generic APIs retain their admission behavior.

Source-specific compositions retain their numerical profile. Native KISS Float32, general PocketFFT and the optional Aubio Ooura profile are distinct choices. Aubio source polar outputs can feed reused source descriptors directly; a polar-to-complex-to-polar conversion can alter histogram decisions. Source recursive filters retain double coefficients and state, narrowing only at source Float32 I/O. Fractional onset offsets and UInt32 last-onset sample timestamps are distinct outputs.

The common catalogue and cold runtime are MIT components. The ordinary portable SDK does not export or link optional research family adapters. `BARELIEF_MIR_NATIVE_REFERENCES` enables the optional desktop composition, whose source-family GPL/AGPL obligations remain explicit. Pinned source manifests and licenses accompany those family dependencies. Production execution uses local C++ implementations; original DLLs and Python tooling are test infrastructure only.

The `mir_reference_inspect` executable queries the selected registry and runs
typed requests. Build options determine which family factories are registered.
The [runner reference](mir-reference-runner.md) describes the CLI transport and
session actions.

Prepared extensions expose settings and physical buffers to the source factory.
The runtime validates declared clocks, meanings and coordinates against the
configured ports. Publication accepts the runtime's opaque origin and managed
coordinate writer. The cold registry retains its own typed clock and event
results.
