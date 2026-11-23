# Native MIR reference runner

The `mir_reference_inspect` target executes the selected source method offline
through the Core native reference registry and uses TinyCBOR for the request
and result. For a Release build, first install the PC SDK with `MIRReferences`,
then build and install Core with `BARELIEF_MIR_NATIVE_REFERENCES=ON` to provide
`MIRBindings`. Enable `BARELIEF_MIR_ESSENTIA_REFERENCES=ON` in Core to register
the Essentia methods. Configure the application with the same MIR options and
build `mir_reference_inspect`. See [the SDK and Core package options](embedded-sdk.md).

| Command | Result |
| --- | --- |
| `mir_reference_inspect --help` | Usage and format reference |
| `mir_reference_inspect --catalogue` | TSV with stable kinds, source revisions, native lifecycle and prepared registration |
| `mir_reference_inspect --describe KIND [--output FILE]` | Default method description as CBOR |
| `mir_reference_inspect --run REQUEST.cbor [--output FILE]` | Method execution and typed result as CBOR |

Without `--output`, binary results go to stdout. File export stages the result
in the destination directory and replaces the target after writing and closing
succeed. Diagnostics go to stderr.
Exit 0 denotes success, exit 1 a failed request, action or export, and exit 2
invalid command-line arguments. Readable source diagnostics include the stage,
code, source error class and message. A method can have a prepared registration
and still run here through its cold source `Session`.

## Request version 1

The request is one CBOR item with definite-length arrays and UTF-8 text.
The following notation shows its structure. Each identifier in capitals stands
for the indicated value.

```text
["mir_reference_request", 1, KIND, SETTINGS, ACTIONS]
SETTINGS = [[NAME, VALUE], ...]
ACTIONS  = [ACTION, ...]
ACTION   = ["continue" | "batch_complete" | "end_of_stream", INPUTS, STAMP]
         | ["reset"] | ["recreate"]
INPUTS   = [[NAME, VALUE], ...]
VALUE    = [RUNTIME_TYPE_NAME, PAYLOAD]
```

Settings apply to the entire session. Omitted settings use the source factory's
defaults. Named inputs and settings use the exact case from the source binding.
An explicit `["none", null]` is a present native value. `[]` sends no inputs.
An empty `end_of_stream` closes a continuing source and asks that source to
drain. Native reset delegates to the source, while recreate builds fresh source
state with the same settings. The first failing action ends the request.

The stable type names come from `mir_native_runtime::value_type_name`.

| Type name | Payload |
| --- | --- |
| `float32`, `float64` | CBOR Float32 or Float64 of exactly the named width, including IEEE NaN, infinities and signed zero |
| `int32`, `int64`, `uint32` | Checked CBOR integer in the corresponding range |
| `bool`, `utf8`, `none` | CBOR boolean, UTF-8 text, or null |
| `*_vector` | Array of elements of the declared type |
| `*_ragged` | Array of rows, each retaining its own length |
| `*_tensor` | `[[DIMENSION, ...], [ELEMENT, ...]]` in C order. Rank zero has one element. A zero extent has no elements. |
| `complex32_*`, `complex64_*` | Each element is `[REAL, IMAGINARY]` with Float32 or Float64 components, corresponding to NumPy complex64 or complex128 |
| `event_groups` | Array of `[GROUP_ID, [FEATURE, ...]]` pairs |

A feature is `[TIMESTAMP, DURATION, FLOAT32_VALUES, LABEL]`. A present
timestamp or duration is the exact signed Int32 `[SECONDS, NANOSECONDS]`
pair. An absent field is null. An empty group has its ID and an empty array.

A stamp is either null for the default `FrameStamp`, or this array in order.

```text
[stream_id, sequence, generation, epoch, graph_revision, source_sequence,
 producer_epoch, timestamp_ticks, available, discontinuity, sample_begin,
 sample_count, latency_samples, has_sample_interval, [latency_numerator,
 latency_denominator], frequency_dependent_latency]
```

CBOR integers retain all 64 bits for sequence fields, signed ticks, sample
positions and delay ratios. Set source clock controls such as sample rate and
source timestamps through the method's own settings or inputs. Stamp metadata
passes through the runtime observation.

## Results

```text
["mir_reference_description", 1, DEFAULT_DESCRIPTION_OR_NULL, STATUS]
["mir_reference_result", 1, DEFAULT_DESCRIPTION_OR_NULL,
 QUALIFIED_DESCRIPTION_OR_NULL, SETTINGS, STEPS, STATUS]
DESCRIPTION = [kind, library, source_name, revision, cold_mode, native_reset,
               prepared_registered, INPUT_PORTS, OUTPUT_PORTS]
PORT        = [name, declared_type, [allowed_type, ...]]
STEP        = [action, STATUS, STAMP_OR_NULL, OUTPUTS]
OUTPUT      = [name, VALUE, [[axis_name, unit, FLOAT64_COORDINATES], ...]]
STATUS      = [phase, code, source_class, message]
```

A run includes the default schema from the catalogue, the actual schema after
opening with explicit settings, and the explicit settings themselves. The
catalogue exposes the default ports. Individual parameter defaults are defined
by the source factories. Output port alternatives list every admitted type and
each result value reports its actual type. The step array may have indefinite
CBOR length so the runner can retain just the current native result while
collecting encoded observations. A reset or recreate step carries a status,
a null stamp and no outputs. On an action error, the result preserves prior
steps and includes the failing step. A failure before execution has no steps.
The request and encoded result are each limited to 256 MiB. Each call uses the
runtime's 32-port and 2^26 input/output element transport limits. The request
is checked before execution. Input actions are decoded one at a time, using
the same input element limit to bound allocation during decoding.

## Example

This request asks libfmp for chord labels with an explicit nonchord label.
The example uses the optional Python `cbor2` package to create the request and
display the result. The executable needs only the binary documents.

```python
import cbor2
from pathlib import Path

request = [
    "mir_reference_request", 1, "mir.libfmp.get_chord_labels",
    [["nonchord", ["bool", True]]],
    [["batch_complete", [], None]],
]
Path("request.cbor").write_bytes(cbor2.dumps(request))
```

Run from the directory containing the request, using the path of your built
executable.

```powershell
Set-Location C:\path\to\request-directory
& C:\path\to\mir_reference_inspect.exe --run request.cbor --output result.cbor
```

```python
import cbor2
from pathlib import Path

result = cbor2.loads(Path("result.cbor").read_bytes())
print(result[5][0][3])
```

The exported `chord_labels` has type `utf8_vector` and ends in `"N"`.
