# RBPLZ compiler threat model

Recorded: 2026-11-13

## Scope

This threat model covers the standalone RBPLZ compiler, frontend, bytecode image
codec, packaged runner, native runtime, local function hot reload, build scripts,
and the boundary to optional privileged host intrinsics.

Network implementation is explicitly outside this project. Future peer-to-peer
transport, remote protocols, routing, messaging, and network cryptography belong
in the separate network project. Local named pipes and Unix-domain sockets remain
in this model because the current compiler uses them for local hot reload.

## Assets to protect

- The integrity of compiler and runtime source code.
- The integrity and availability of compiler and packaged-program processes.
- The confidentiality and integrity of files reachable during compilation.
- The integrity of RBX2 bytecode and RBU3 function updates.
- The separation between ordinary RBPLZ programs and trusted host operations.
- Build artifacts, toolchain inputs, and release provenance.

## Trust boundaries

1. RBPLZ source, command-line arguments, import paths, and imported files enter
   the native compiler as untrusted input.
2. RBX2 bytecode and embedded executable payloads enter the native runtime as
   untrusted until fully validated.
3. RBU3 hot-reload packets cross a local interprocess boundary.
4. Ordinary RBPLZ bytecode crosses into trusted host operations only through the
   fixed intrinsic interface. A normal packaged executable has no host provider.
5. Zig, PowerShell, the operating system, and downloaded build tools are
   supply-chain dependencies outside the C runtime's control.

## Attacker capabilities considered

- Provide malformed source, deeply nested syntax, hostile import graphs, and
  very large files.
- Provide or corrupt RBX2 bytecode, an embedded payload, or an RBU3 update.
- Run another process under the same local account and connect to predictable
  local hot-reload endpoints.
- Cause partial I/O, allocation pressure, long-running loops, or deep recursion.
- Modify build inputs or replace an unverified downloaded toolchain archive.

Remote peers and hostile network packets are not in this compiler-only scope.
They must be modeled in the separate network project before integration.

## Entry points and privileged operations

External input enters through `rbplzc` arguments, source bytes, string literals,
import paths, timestamps used by watch mode, executable payload bytes, bytecode
headers and operands, local update packets, and trusted intrinsic arguments.

Privileged operations include reading imports, writing compiler outputs, loading
and executing bytecode, and replacing function bodies. Internet and Tor
operations are excluded from implementation here.

## Confirmed findings

| ID | Severity | Finding | Evidence | Planned phase |
| --- | --- | --- | --- | --- |
| RB-001 | High | Bytecode decoding bounds counts and opcode numbers but does not validate each operand, stack effect, jump target, or function reference before execution. Several runtime paths directly index locals, globals, and constants. A malformed image can crash or corrupt the process. | `rbplz_core.c:416-451`; `rbplz_runtime.c:248-253,307-354` | 3 |
| RB-002 | High | Execution has no instruction, recursion, call-depth, or runtime memory budget. Infinite loops, deep recursion, and allocation growth can exhaust a host. | `rbplz_runtime.c:307-383` | 7 |
| RB-003 | Resolved locally | Production packages disable hot reload. Opted-in local updates use a 256-bit bearer token, token-derived endpoint, owner-only endpoint permissions, bounded I/O, strict RBU3 validation, and stale-function fingerprints. | `rbplz_runner.c`; `rbplz_runtime.c`; `rbplz_compiler.c`; `tests/native_hot_reload_tests.c` | 5 |
| RB-004 | High | RBX2 and RBU3 use a fixed XOR mask. This provides neither confidentiality, authenticity, nor tamper protection for stored artifacts. | `rbplz_core.c` | 3, 5, and 9 |
| RB-005 | High | Imports accept absolute paths and traversal outside the source tree. No allowed import root or source-size budget is enforced. | `rbplz_core.c:111-126`; `rbplz_frontend.c:483-503` | 4 |
| RB-006 | High | Allocation-size arithmetic and growth doubling are not consistently checked for overflow. Failed allocation terminates the process instead of returning a controlled compilation/runtime error. | `rbplz_core.c:37-42,206-214,355-366`; vector growth throughout `rbplz_frontend.c`; `rbplz_runtime.c:147,240-242,280,309,328-340` | 2 |
| RB-007 | Medium | Parser expression nesting and recursive import loading have no depth limit, allowing stack exhaustion. | `rbplz_frontend.c:305-454,483-503` | 4 |
| RB-008 | Medium | `rb_write_file` can skip `fclose` after a short write because of Boolean short-circuiting, leaking a file handle and losing close errors. | `rbplz_core.c:169-174` | 2 |
| RB-009 | Medium | Two path helpers use relational comparison on pointers when one pointer may be null. That comparison is not portable C behavior. | `rbplz_core.c:102-108`; `rbplz_compiler.c:45-48` | 2 |
| RB-010 | Medium | Watch mode can derive a timestamp array from a rejected compilation whose source count differs from the retained compilation, then index it using the retained count. | `rbplz_compiler.c:148-170` | 2 or 5 |
| RB-011 | Medium | Unix update sending assumes one `write` or `read` transfers the entire buffer. Partial I/O is legal and can make updates unreliable. | `rbplz_compiler.c:140-144` | 5 |
| RB-012 | Medium | Hot-reload coordination uses `volatile bool` instead of C atomics or consistent locking. The Windows shutdown path closes the thread handle after a fixed wait without proving the worker exited. | `rbplz_runtime.c:41-42,455-496` | 2 and 5 |
| RB-013 | Medium | The runner reads its entire executable before applying the 256 MiB embedded-payload limit. A replaced oversized executable can cause excessive memory use first. | `rbplz_runner.c:28-40` | 2 or 7 |
| RB-014 | Medium | The Zig installer downloads and expands a fixed URL without verifying a checksum or signature. | `scripts/install-toolchain.ps1` | 14 |

Severity describes potential impact and exposure, not a claim of demonstrated
code execution. Exploitability must be tested in the relevant later phase.

## Hardcoded material review

No stored credential or private key was found in maintained compiler source. The
fixed byte array used by RBX2/RBU3 is a public obfuscation mask and must not be
treated as a secret. Test data contains credential-shaped sentinel text by design.

## Required invariants

- No bytecode executes until its complete control flow, stack behavior, operands,
  references, and size limits have been validated.
- Ordinary programs cannot invoke trusted host operations without an explicit
  host capability.
- Imports stay within an explicitly configured root by default.
- Runtime resources are bounded independently of program cooperation.
- Production execution does not expose hot reload unless explicitly enabled and
  authenticated.
- Build inputs and release artifacts have verifiable provenance.
- A failure leaves the last known-good source and artifacts intact.

These are target invariants. The current baseline does not yet satisfy all of
them.

## Phase 2 resolution status

Updated: 2026-11-16

- RB-006 is resolved for single allocations and container growth. Checked
  addition and multiplication now cover native allocation sizes, hard limits
  cover strings, arrays, stacks, variables, functions, constants, instructions,
  files, and internal buffers, and limit or allocation failure terminates the
  process with a controlled error. A cumulative process memory budget remains a
  Phase 7 requirement.
- RB-008 is resolved. Output streams are always closed, and compiler outputs are
  written to a same-directory temporary file before atomic replacement.
- RB-009 is resolved. Path separator selection no longer orders null pointers.
- RB-010 is resolved. Watch mode always rebuilds timestamps from the compilation
  it actually retains.
- The memory-lifetime portion of RB-012 is resolved with C17 atomic thread state
  and a proven worker join before runtime teardown. A stalled local update can
  still delay shutdown and belongs to Phase 5 endpoint hardening.
- RB-013 is resolved. The packaged runner reads its fixed footer first and then
  reads only the bounded embedded payload instead of loading the complete
  executable.
- RB-001 is only partially mitigated. Allocation-producing instructions now
  reject negative, oversized, and stack-inconsistent counts at runtime, but the
  complete bytecode validator required by Phase 3 does not exist yet.
- RB-005 now has a hard 256 MiB file-read ceiling, but import confinement and a
  smaller configurable source limit remain open for Phase 4.

Windows ASan, leak detection, UBSan, copy-on-write stress, allocation overflow,
index failure, and atomic-write tests pass. Linux execution and sanitizers remain
untested because this host has no Linux environment.

## Phase 3 resolution status

Updated: 2026-11-17

- RB-001 is resolved for maintained native execution paths. Complete
  program validation covers headers, versions, canonical strings, constants,
  identifiers, opcodes, operands, references, arities, jumps, source metadata,
  stack effects, merge depths, and fallthrough before execution.
- The instruction, function-call-depth, and stack portions of RB-002 are
  resolved with configurable finite limits in the native interpreter and the
  native interpreter. Cumulative memory, elapsed time, and process isolation
  remain Phase 7 work.
- RB-003 remains open. Update bytecode is now validated as a complete candidate
  before installation, but the predictable local endpoint does not authenticate
  its sender and packaged programs still enable it.
- RB-004 remains open for confidentiality and authenticity. The fixed mask is
  documented as obfuscation only. Malformed or tampered bytes fail validation,
  but no signature proves origin.
Native targeted tests and 10,000 deterministic RBX2/RBU2 mutation rounds pass
under Windows ASan, leak detection, and UBSan. Linux execution remains untested
on this host.

## Phase 4 resolution status

Updated: 2026-11-18

- RB-005 is resolved for the official native compiler. The default import root
  is the canonical directory of the main source. Existing files are resolved
  through the operating system before containment checks, and explicit wider
  roots, per-file size, aggregate size, extension, source-count, and import-depth
  controls are enforced.
- RB-007 is resolved for the maintained native frontend. Recursive
  expression, block, and import parsing is bounded, and constructed expression
  tree depth separately covers flat operator and postfix chains.
- Strict UTF-8, null-byte rejection, finite decimals, token limits, diagnostic
  limits, and literal-redacted statement diagnostics reduce hostile-source and
  data-exposure risks.
Two thousand deterministic structured and binary compiler mutations pass under
Windows ASan, leak detection, and UBSan. Linux execution remains untested on this
host.

## Phase 5 resolution status

Updated: 2026-11-24

- RB-003 is resolved for maintained Windows native execution paths.
  Production packages expose no update endpoint. Developer builds require an
  explicit build flag and 256-bit token.
- Windows rejects remote pipe clients and applies a protected owner/System DACL;
  the test gate reads the live pipe DACL and verifies its two entries. Unix uses
  a restrictive umask and socket mode `0600`, but has only cross-build evidence.
- Token-derived endpoint names prevent unauthenticated endpoint prediction, and
  constant-time token comparison authenticates requests that know the endpoint.
- RBU3 expected fingerprints reject stale replacement packets. All replacements
  validate before the atomic install pass, so failed updates preserve the active
  functions.
- Partial transfers, interrupted clients, stalled clients, simultaneous requests,
  startup failure, and shutdown are bounded and tested.
- RB-004 remains open for signatures and confidentiality of stored RBX2/RBU3
  files. Live local updates are authenticated, but stored artifacts are not
  digitally signed.

The combined Windows gate passes native regression, packaging, compiler fuzzing,
memory sanitizers, 10,000 RBX2/RBU3 mutation rounds, the dedicated hot-reload
security suite. Linux execution remains untested.
