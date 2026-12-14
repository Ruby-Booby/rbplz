# Phase 2 memory-hardening report

Recorded: 2026-11-16

## Outcome

The Windows memory-hardening gate passes, but Phase 2 is not declared complete
for all supported targets. Windows AddressSanitizer, leak detection, and
UndefinedBehaviorSanitizer pass with no findings in the enabled compiler and
runtime cases. Linux artifacts cross-build with warnings treated as errors, but
cannot be executed or sanitized because no Linux environment is installed.

At the time of recording, the project lacked a repository baseline and configured
author identity. The repository limitation has since been resolved; missing Linux
execution evidence still prevents a global phase-complete claim.

No network, Tor, crawling, routing, messaging, or remote-protocol code was
changed. Local hot-reload thread lifetime was changed only where required to
remove a native data race and teardown hazard.

## Features implemented

- Checked size addition and multiplication for native allocations.
- Overflow-safe dynamic capacity growth.
- Hard limits for a single allocation, files, strings, buffers, arrays, runtime
  stacks, variables, functions, constants, and instructions.
- Bounded runtime allocation counts for array, call, and print bytecode paths.
- Atomic compiler-output replacement using a same-directory temporary file.
- Streaming packaged-program payload loading instead of whole-executable reads.
- C17 atomic hot-reload state and complete worker shutdown before lock teardown.
- Dedicated native memory boundary tests and packaged-runtime sanitizer tests.

## Existing features preserved

The Windows compiler and runtime still accept the existing language suite,
preserve copy-on-write arrays, package Windows and Linux executables, emit RBX2
images, and preserve the existing trusted-host boundary. No source syntax or
documented value semantics changed.

## Bugs discovered

- The first negative-index regression expected an array-bounds diagnostic, while
  the runtime correctly rejects a negative integer before array lookup. The test
  expectation was corrected.
- The benchmark harness initially sampled Phase 2 under substantially different
  process timings from the Phase 1 run. There is no retained pre-change binary or
  repository revision for controlled same-session A/B measurement.

## Bugs fixed

- Output files no longer leak a stream after a short write.
- Failed writes no longer replace the last valid output with a partial file.
- Null path-separator pointers are no longer compared relationally.
- Dynamic container growth no longer wraps allocation sizes.
- Watch mode no longer creates timestamp state from a rejected source graph.
- Hot-reload state no longer uses `volatile` as thread synchronization.
- Runtime teardown no longer destroys synchronization state before the reload
  worker has exited.
- The runner no longer reads an arbitrarily large executable before applying its
  embedded-payload limit.
- Malformed negative or oversized allocation counts no longer reach native array
  allocation paths.
- A malformed update decode no longer leaks its decoded program identifier.

## Security vulnerabilities fixed

Threat-model findings RB-006, RB-008, RB-009, RB-010, and RB-013 are resolved.
The memory-lifetime portion of RB-012 is resolved. RB-001 and RB-005 received
limited memory-safety mitigations but remain open for their dedicated phases.

## Tests executed

| Test | Result |
| --- | --- |
| C17 Windows compiler and runner build with `-Wall -Wextra -Werror` | Passed |
| C17 Linux-musl cross-build with the same warning gates | Passed |
| Existing native language/package suite | Passed |
| Copy-on-write mutation loop, 2000 iterations | Passed |
| Negative, empty-array, and overflowing indexes | Rejected with controlled runtime errors |
| Out-of-range string split | Rejected with a controlled runtime error |
| Checked-add and checked-array allocation overflow | Rejected before allocation |
| Oversized internal buffer request | Rejected before memory access |
| Atomic output replacement and readback | Passed; no temporary output remained |
| AddressSanitizer with leak detection | Passed enabled compiler/runtime cases |
| UndefinedBehaviorSanitizer | Passed enabled compiler/runtime cases |
| Linux runtime execution and sanitizer run | Not run; no Linux environment |

The sanitizer suite builds both the compiler and runner with
`-fsanitize=address,undefined`, packages sanitized RBPLZ programs, exercises both
successful and error cleanup, and rejects any sanitizer summary as a failure.

## Remaining vulnerabilities and limitations

- Strict validation of every bytecode operand, control-flow edge, stack effect,
  and function reference remains Phase 3.
- Parser depth, import depth, import-root confinement, and configurable source
  budgets remain Phase 4.
- Authentication and authorization of local hot reload remain Phase 5.
- Cumulative process memory, instruction, recursion, and time budgets remain
  Phase 7.
- Recursive display and equality on deeply nested arrays are not yet protected by
  a runtime depth budget.
- Allocation failure is memory-safe but process-fatal; the operating system
  reclaims process memory. Recovering inside the same process would require an
  error-propagation redesign and has not been claimed.
- Linux runtime and sanitizer behavior is unverified.

## Files modified

- `src/native/rbplz_core.h`
- `src/native/rbplz_core.c`
- `src/native/rbplz_frontend.c`
- `src/native/rbplz_runtime.c`
- `src/native/rbplz_compiler.c`
- `src/native/rbplz_runner.c`
- `tests/native_memory_tests.c`
- `scripts/test-memory-safety.ps1`
- `scripts/verify-local.ps1`
- `README.md`
- `docs/THREAT_MODEL.md`
- `docs/PHASE_2_MEMORY_HARDENING.md`

## Performance

The final ten-run Windows sample recorded these medians after hardening:

| Case | Phase 1 median | Phase 2 observed median |
| --- | ---: | ---: |
| Check the sample | 19.468 ms | 79.532 ms |
| Compile a representative image | 23.490 ms | 77.864 ms |
| Package the benchmark | 31.489 ms | 80.001 ms |
| Run 100000 integer additions | 77.291 ms | 169.057 ms |

The raw Phase 2 result is stored in the ignored
`.tools/phase2-memory-hardening/windows-final.json` path. These runs were
recorded on different days and system states, so they demonstrate an observed
regression but do not isolate its cause. Security checks remain enabled; no check
was removed to improve the number. Controlled profiling is required before the
performance phase.

## Completion requirement

Not globally passed. All enabled Windows memory-safety tests pass without an
unexplained sanitizer finding. Linux execution and sanitizer coverage are absent,
and the clean-branch requirement from Phase 1 is unresolved.

## Next implementation

Do not start Phase 3 automatically. First install or provide a Linux execution
environment, configure the Git identity and repository scope for the security
branch, rerun the combined gate, and record the Linux results. Then Phase 3 can
add strict bytecode validation and malformed-image fuzzing without mixing phases.
