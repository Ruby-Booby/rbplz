# Phase 3: bytecode and execution security report

Updated: 2026-11-17

## Status

The local Windows bytecode-execution acceptance gate passes. Phase 3 is not a
global release gate: Linux artifacts cross-compile but could not be executed on
this machine, and signed release artifacts plus authenticated local update
verification are not implemented. No network transport, routing, messaging, or
network protocol was added.

## Features implemented

- Added a strict native validator for complete programs and replacement
  functions before execution or installation.
- Validated headers, exact versions, lengths, canonical strings, identifiers,
  constants, finite decimals, all opcodes and operands, source metadata,
  function arities, intrinsic names and arities, jump destinations, stack
  underflow, merge depths, and fallthrough.
- Added configurable native instruction, function-call-depth, and stack-item
  budgets.
- Kept ordinary execution separate from trusted execution. Native packaged
  programs deny privileged host intrinsics.
- Documented RBX2/RBU2 encoding, versioning, validation, limits, and the fact
  that fixed XOR is not a security control.

## Existing features preserved

The language regression suite still passes, including dynamic values, numeric
and string operations, comparisons, split behavior, arrays and copy-on-write,
functions, imports, loops, packaged native executables, and compatible function
replacement.

## Bugs and vulnerabilities discovered

- A targeted control-flow test initially reached `return` with an empty stack
  before reaching its intended inconsistent merge. The validator rejected the
  program correctly; the test was rebuilt so only the merge-depth defect makes
  it invalid.
- The native runtime had no per-run instruction or call-depth budget.

## Bugs and vulnerabilities fixed

- RB-001 is resolved for the maintained native execution path:
  malformed bytecode is rejected before execution.
- The instruction, call-depth, and stack portions of RB-002 are resolved. A
  cumulative process-memory and elapsed-time budget remains Phase 7 work.
- Live replacements are validated as one candidate program before installation.
- Non-canonical 7-bit lengths, embedded nulls, non-finite decimals, trailing
  data, and invalid packet types are rejected.

RB-003 remains open because packaged programs still expose unauthenticated local
hot reload. RB-004 remains open for authenticity and confidentiality because
XOR is only obfuscation. Those items require the dedicated Phase 5 update design;
they are not network features.

## Tests executed

All listed Windows checks passed:

- Native compiler and runner regression tests.
- Native memory limits and failure-path tests.
- AddressSanitizer with leak detection and UndefinedBehaviorSanitizer.
- Targeted invalid local, jump, operand, integer, intrinsic, source, function,
  entry, control-flow merge, stack, recursion, and instruction-budget cases.
- 10,000 deterministic RBX2 and RBU2 mutation rounds under sanitizers.
- Truncation checks and decoding of a representative compiled image.

The Windows and Linux compiler artifacts cross-built successfully. Linux
execution, Linux sanitizers, and cross-platform output comparison could not run
because no Linux environment is installed. The directory is not a Git
repository, so a security branch and commit-level provenance are also absent.

## Files modified or added

Compiler project:

- `src/native/rbplz_core.h`
- `src/native/rbplz_core.c`
- `src/native/rbplz_frontend.c`
- `src/native/rbplz_runtime.c`
- `tests/native_bytecode_tests.c`
- `tests/native_memory_tests.c`
- `scripts/test-bytecode-security.ps1`
- `scripts/test-memory-safety.ps1`
- `scripts/verify-local.ps1`
- `docs/BYTECODE.md`
- `docs/THREAT_MODEL.md`
- `docs/PHASE_3_BYTECODE_SECURITY.md`
- `README.md`

Rebuilt artifacts:

- Windows SHA-256:
  `49203B5BFA0DADEB7038235FFCE64B0CF0186A45B18D95DF173228CD851612D5`
- Linux SHA-256:
  `DA08873993BB1A201779B600A2E3B184175C319B7C5BE9DB5F6DD88171D7D431`

## Performance observation

Seven Windows samples produced these medians on the recorded machine state:

- Check sample: 46.662 ms, maximum peak working set 3.941 MiB.
- Compile representative image: 50.590 ms, maximum peak working set 6.902 MiB.
- Build packaged benchmark: 41.207 ms, maximum peak working set 5.453 MiB.
- Run 100,000 additions: 158.362 ms, maximum peak working set 4.992 MiB.

These values are not a controlled A/B comparison and do not prove that the
security changes caused an improvement or regression.

## Completion decision and next work

The Windows requirement that invalid bytecode cannot bypass validation or gain
ordinary host access passes. The complete Phase 3 checklist does not pass because
artifact signing, authenticated update verification, and Linux execution remain
unverified or missing. Phase 4 compiler/import hardening subsequently proceeded
under explicit user authorization while these platform and signing limitations
remained recorded.
