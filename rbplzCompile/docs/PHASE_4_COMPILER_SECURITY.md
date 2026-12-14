# Phase 4: compiler and import security report

Updated: 2026-11-18

## Status

The local Windows compiler and import acceptance gate passes. The phase is not a
global release gate because the Linux compiler cross-builds but cannot be run or
compared on this machine. No network, routing, messaging, transport, or remote
protocol code was added.

## Features implemented

- Confined native imports to the canonical directory containing the main source
  by default. `--import-root` explicitly selects a broader existing root.
- Resolved existing native source paths through the operating system before the
  root check, including Windows junctions and symbolic links and POSIX symbolic
  links.
- Required imported names to be nonempty `.rbplz` paths.
- Added configurable per-file, total-source, parse-depth, and import-depth limits
  to the C API and command line.
- Added fixed limits for source files, tokens, and diagnostics.
- Added strict UTF-8 and embedded-null validation before lexing. A UTF-8 byte
  order mark is accepted.
- Bounded recursive expression and block parsing plus constructed expression
  tree depth. This covers nested parentheses and unary expressions, flat binary
  chains, repeated calls, and repeated indexing.
- Rejected non-finite decimal literals during source checking.
- Canonicalized the main path used to derive program and function identities, so
  equivalent source paths produce identical images.
- Removed literal contents from statement-boundary diagnostics.

## Existing features preserved

All existing language and packaging regression cases pass: dynamic values,
functions, imports within the project, top-level execution, arrays and
copy-on-write, strings, arithmetic, comparisons, loops, split operations, native
Windows packaging, Linux cross-packaging, image creation, and compatible function
updates.

Existing projects whose imports stay under the main source directory require no
option changes. A project that deliberately shares source from a parent or
sibling directory must now provide an explicit `--import-root` covering that
directory. This compatibility change is intentional because silent traversal
outside the project was the vulnerability being fixed.

## Bugs and vulnerabilities discovered

- Native imports accepted absolute paths and `..` traversal without a root
  boundary.
- Compiler source limits reused the general 256 MiB file ceiling and did not
  bound aggregate project source.
- Parser expression, block, and import recursion were unbounded.
- Flat binary and postfix expression chains built deep trees without increasing
  the recursive parser counter and could overflow later compilation recursion.
- Token and diagnostic counts were not bounded independently of byte size.
- Non-finite decimal literals could pass `check` and fail only during image
  validation.
- Some diagnostics echoed complete string-literal token contents.
- Initial Windows final-path output retained the `\\?\` device prefix. Joining a
  relative import containing `..` to that form prevented normal resolution. The
  targeted confinement test exposed and verified the correction.

## Bugs and vulnerabilities fixed

- RB-005 is resolved for the official native compiler: imports are canonical,
  root-confined, size-bounded, extension-validated, and cycle-checked.
- RB-007 is resolved for the maintained native frontend: recursive
  parse/import depth and final expression-tree depth are bounded.
- Hostile UTF-8, null bytes, source expansion, token flooding, diagnostic
  flooding, decimal overflow, and secret-bearing malformed statements now fail
  predictably.

## Tests executed

All listed Windows checks passed:

- Existing native compiler, runtime, packaging, import, language, and English-only
  regression gates.
- Relative and absolute traversal outside the default import root.
- An explicitly authorized wider import root.
- Missing imports, invalid extensions, circular imports, and excessive import
  depth.
- Invalid UTF-8, embedded null bytes, non-finite decimals, per-file size, and
  aggregate source size.
- Deep parentheses, nested blocks, flat binary chains, and postfix chains.
- Diagnostic literal-redaction check.
- Deterministic image comparison from two equivalent canonical paths.
- 2,000 deterministic mixed binary and structured source mutations under
  AddressSanitizer, leak detection, and UndefinedBehaviorSanitizer.

Windows and Linux compiler artifacts build successfully. Linux execution,
sanitizers, and Windows-to-Linux output comparison remain unavailable because no
Linux environment is installed. At the time of recording, branch and commit
provenance were unavailable; the project is now maintained in Git.

## Files modified or added

Compiler project:

- `src/native/rbplz_core.h`
- `src/native/rbplz_core.c`
- `src/native/rbplz_frontend.c`
- `src/native/rbplz_compiler.c`
- `tests/native_compiler_fuzz_tests.c`
- `scripts/test-compiler-security.ps1`
- `scripts/verify-local.ps1`
- `docs/PHASE_4_COMPILER_SECURITY.md`
- `docs/THREAT_MODEL.md`
- `README.md`

Rebuilt artifacts:

- Windows SHA-256:
  `B088FD5F7DB12B3352B556E87AE1DE586B3BB78771F592A1BB6B4E302518322E`
- Linux SHA-256:
  `6DE6717A54433186E37EA7B86BC618D31344654A448883280B02556CB1557BF6`

## Performance observation

Seven Windows samples produced these medians on the recorded machine state:

- Check sample: 52.320 ms, maximum peak working set 5.492 MiB.
- Compile representative image: 67.216 ms, maximum peak working set 6.898 MiB.
- Build packaged benchmark: 48.342 ms, maximum peak working set 4.867 MiB.
- Run 100,000 additions: 122.956 ms, maximum peak working set 5.449 MiB.

These are not controlled A/B measurements, so they do not prove that Phase 4
caused an improvement or regression.

## Remaining limitations and next work

- Linux execution and sanitizer evidence are missing.
- There is a check/open timing window for a hostile local process that can
  replace a permitted file while compilation is in progress. Stronger process
  isolation belongs to Phase 7.
- Source memory is bounded by per-file and aggregate byte limits, but a
  cumulative process-memory budget remains Phase 7 work.
- Artifact signatures and authenticated local updates remain open from Phase 3
  and Phase 5.

The Windows Phase 4 completion requirement passes. The global phase remains
unverified on Linux. The next ordered work is Phase 5 local hot-reload security;
it is local interprocess hardening, not implementation of the separate network.
