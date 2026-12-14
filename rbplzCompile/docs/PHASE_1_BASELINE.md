# Phase 1 baseline report

Recorded: 2026-11-13

## Outcome

Phase 1 is partially complete and its completion gate has not passed. Windows
builds, native tests, and repeatable performance measurements pass. Linux
artifacts cross-build successfully and have valid ELF
headers, but Linux execution was not tested because WSL or another Linux host is
not installed. The workspace is not a Git repository, so there is no existing
history from which to create a clean security branch or trigger CI on every
change.

No later phase should be started until those limitations are accepted or fixed.

## Scope decision

The user explicitly moved all network implementation to a separate project.
This compiler project will not implement peer transport, messaging, routing,
network cryptography, Tor, crawling, or remote protocols. Local hot-reload IPC
remains in scope because it is part of the current compiler/runtime.

## Components inspected

- All five native C implementation files under `src/native`.
- The public native header and RBX2/RBU2 image codec.
- The compiler, runner, runtime, frontend, imports, watch mode, and hot reload.
- All compiler build, test, and toolchain-install scripts.
- All compiler examples and tests.
- `README.md` and the complete language reference in `LANGUAGE.md`.
There is no standalone standard-library directory. `pr` is compiled directly as
a runtime operation, while privileged host operations use a fixed intrinsic
surface. That surface is not a general-purpose standard library.

## Current language feature record

`LANGUAGE.md` records the implemented syntax and semantics: top-level execution,
relative imports, dynamic values, arbitrary-size integers, decimals, strings,
copy-on-write arrays, inclusive ranges, function values, automatic local scope,
explicit global access, numeric and string-specific operators, comparisons,
short-circuit Boolean logic, zero-based string splitting, branches, loops,
array access, runtime diagnostics, and trusted host built-ins.

Known incomplete or intentionally limited areas include nested indexed assignment,
the absence of structured exception handling and async execution, no formal
module/namespace system, no configurable import root, no execution budgets, and
no documented stable bytecode compatibility contract beyond the current RBX2
and RBU2 identifiers.

## Dead, duplicated, and generated code review

- `rb_file_exists`, `rb_copy_file`, and `rb_buffer_read_i64` have declarations
  and implementations but no maintained call sites.
- `RB_EXPORT` is defined but unused.
- `RB_OP_AND` and `RB_OP_OR` remain decodable and executable, but the current
  frontend emits jump-based short-circuit logic instead of those opcodes.
- IDE metadata under `src/native/.idea` was generated local state and was removed.
- Build caches and third-party toolchains remain in the ignored `.tools`
  directory.

Dead items were recorded but not removed from the bytecode/runtime surface in
Phase 1 because removal could break compatibility with existing RBX2 images.

## Build environment

| Item | Value |
| --- | --- |
| Host | Windows 11 Home 10.0.26200 |
| CPU | Intel Core Ultra 7 258V, 8 logical processors |
| Memory | 31.57 GiB |
| PowerShell | 7.6.9 |
| Zig | 0.16.0 |

The first cross-platform build with absent Zig/libc caches took 210.321 seconds.
An immediate warm Windows and Linux compiler rebuild took 19.876 seconds.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `artifacts/rbplzc.exe` | 323072 | `0EECBE5503C478450A8EEF5776FAF3B55F2BC5ED4D66EEEE3DB31BF2233F9587` |
| `artifacts/rbplzc-linux` | 300176 | `67B8C7B6DC5F545653D048C605CBC500A2D11E31FC9501183D3462D9167DE4AA` |

## Test results

| Gate | Result | Elapsed |
| --- | --- | ---: |
| Native compiler/runtime/package/language/English-only suite | Passed | 1.331 s, build excluded |
| Windows packaged-program execution and expected output | Passed | Included above |
| Linux compiler and packaged-program cross-build | Passed | Included in build |
| Linux ELF header validation | Passed | Included above |
| Linux execution | Not run | No Linux environment installed |

`scripts/verify-local.ps1` now runs the local build and compiler regression gates
in one command. It is repeatable but is not yet a true per-change CI trigger.

## Performance baseline

The benchmark uses ten measured runs after a warmup. Process startup is included.
Peak memory is the maximum working set observed by a 1 ms sampler, so very short
processes may peak between samples. Full raw results are written to the ignored
`.tools/phase1-baseline/windows.json` path.

| Case | Median | P95 | Maximum sampled working set |
| --- | ---: | ---: | ---: |
| Check `examples/sample.rbplz` | 19.468 ms | 29.388 ms | 4.922 MiB |
| Compile a representative RBPLZ source to RBX2 | 23.490 ms | 48.028 ms | 6.355 MiB |
| Package the benchmark executable | 31.489 ms | 77.166 ms | 4.668 MiB |
| Run 100000 integer additions | 77.291 ms | 98.974 ms | 4.762 MiB |

The measurements are baselines, not general throughput claims. Use
`scripts/benchmark-compiler.ps1` to repeat them on the same or another Windows
host.

## Required phase progress report

### Features implemented

- Added one-command local verification.
- Added a repeatable compiler/runtime performance and memory benchmark.
- Added a threat model and recorded security baseline.

### Existing features preserved

All existing native compiler, runtime, package, import, and language regression
tests continue to pass on Windows. No language or runtime behavior was changed.

### Bugs discovered

- Short writes can leak a file handle in `rb_write_file`.
- Pointer ordering involving null pointers is not portable in two path helpers.
- Watch-mode timestamp state can mismatch the retained source list.
- Unix hot-reload sends do not handle partial I/O.
- Hot-reload thread state has data-race and Windows shutdown-lifetime risks.

### Bugs fixed

- Fixed the new benchmark harness after its first run rejected an empty argument
  list.
- Removed generated IDE metadata that was not required by the compiler.

No pre-existing compiler behavior bug was fixed in Phase 1; fixes belong in the
phase that can add and run the appropriate regression or sanitizer test.

### Security vulnerabilities discovered

The primary findings are incomplete bytecode validation, unbounded execution,
unauthenticated hot reload, unrestricted imports, unchecked allocation-size
arithmetic, fixed-XOR obfuscation, parser/import recursion without limits, and an
unverified toolchain download. Details and evidence are in `THREAT_MODEL.md`.

### Security vulnerabilities fixed

None. Phase 1 establishes evidence and automation; it does not mix hardening
changes into the baseline.

### Remaining vulnerabilities and limitations

All findings in `THREAT_MODEL.md` remain open. Linux execution, sanitizer runs,
fuzzing, malformed-bytecode tests, resource-exhaustion tests, and reproducible
release verification remain incomplete. Network implementation is excluded from
this project and has not been qualified by this audit.

### Files modified

- `README.md`
- `docs/THREAT_MODEL.md`
- `docs/PHASE_1_BASELINE.md`
- `scripts/benchmark-compiler.ps1`
- `scripts/verify-local.ps1`
- `tests/benchmark.rbplz`
- Removed `src/native/.idea` generated files.

### Performance changes

None expected. Only tests, documentation, and benchmark tooling changed.

### Completion requirement

Not passed. Windows functionality and recorded baselines pass, but Linux runtime
execution and a clean repository/automated per-change CI gate are absent.

### Next implementation

Resolve the Phase 1 blockers first: decide where repository history should live,
create the security branch from a reviewed baseline, attach `verify-local.ps1` to
the chosen CI system, and execute the same artifacts on Linux. After the Phase 1
gate passes, begin Phase 2 memory hardening with sanitizers and targeted tests.
Do not begin network implementation in this project.
