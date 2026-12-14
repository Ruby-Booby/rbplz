# RBPLZ

RBPLZ is a compact, dynamically typed programming language and hybrid compiler
toolchain implemented in portable C17. The compiler validates `.rbplz` source,
emits a bounded RBX2 bytecode image, and packages that image with a native runtime
as one self-contained Windows or Linux executable.

The project is built around explicit semantics, small deployable artifacts,
defensive input handling, and a narrow boundary between ordinary language code
and privileged host operations.

## Project purpose

RBPLZ is a personal hobby project created for fun. It is not a commercial
product, paid engagement, employer-sponsored project, or official project of any
organization. Nothing in this repository represents a deployed service or a
production commitment. The future network documents are design notes only.

## At a glance

| Area | Current implementation |
| --- | --- |
| Compilation model | Source-to-bytecode compiler with a native packaged runtime |
| Implementation | Portable C17; PowerShell is used for Windows build and test automation |
| Output targets | `win-x64` and `linux-x64` |
| Deployment | One platform-specific executable with no separate RBPLZ runtime install |
| Values | Arbitrary-size integers, decimals, strings, Booleans, arrays, ranges, functions, and `none` |
| Type behavior | Dynamic variables with strict operators and no implicit string/number coercion |
| Memory behavior | Copy-on-write strings and arrays |
| Source organization | Top-level execution, functions, explicit globals, and relative imports |
| Live development | Default-off, authenticated, function-level hot reload |
| Network scope | No network implementation; the future network is maintained as a separate design |

## Compilation pipeline

```text
.rbplz source and imports
          |
          v
 C17 lexer, parser, and bytecode emitter
          |
          v
 complete control-flow and stack validation
          |
          v
     RBX2 program image
          |
          +---------------------> standalone .rbx image
          |
          v
 platform runner template + image
          |
          v
 self-contained native executable
```

The native runner validates the complete image before execution. It checks
format bounds, identifiers, constants, operands, references, jump targets, stack
effects, merge depths, and fallthrough behavior. Runtime instruction, call-depth,
and stack limits provide additional containment after validation.

## Language example

```rbplz
use "helpers.rbplz"

counter = 0
name = "Jimmy"
name -- rightHalf
pr(name, rightHalf)

numbers = [1, 2, 3]
copied = numbers
numbers[0] = 99

calculate(left, right) <
    global counter
    counter = counter + 1
    ret left + right
>

pr(calculate(20, 22))
pr(numbers)
pr(copied)
```

Variables do not require declarations or type annotations. Numeric addition and
string concatenation are intentionally separate operations: `+` performs numeric
addition, while `++` joins strings. Invalid mixed-type operations fail instead of
silently coercing values. Assignment preserves value semantics through
copy-on-write storage.

See [LANGUAGE.md](rbplzCompile/LANGUAGE.md) for the complete implemented syntax and semantics.

## Build from source

The maintained build path uses PowerShell on Windows and a pinned Zig toolchain
to compile the C17 sources for both supported targets.

```powershell
Set-Location .\rbplzCompile
.\scripts\install-toolchain.ps1
.\scripts\build-compiler.ps1
.\scripts\verify-local.ps1
```

Generated compilers are written to `artifacts/`. Toolchains and build caches are
kept in the ignored `.tools/` directory. An existing Zig executable can be used
instead by setting `RBPLZ_ZIG` before running the build.

## Command-line interface

```text
rbplzc check <file.rbplz> [security options]
rbplzc build <file.rbplz> [-o output] [--target win-x64|linux-x64] [security options]
rbplzc image <file.rbplz> [-o output.rbx] [security options]
rbplzc watch <file.rbplz> [security options]
```

Examples from the repository root:

```powershell
.\rbplzCompile\artifacts\rbplzc.exe check .\rbplzCompile\examples\sample.rbplz
.\rbplzCompile\artifacts\rbplzc.exe build .\rbplzCompile\examples\sample.rbplz -o app.exe
.\rbplzCompile\artifacts\rbplzc.exe build .\rbplzCompile\examples\sample.rbplz -o app-linux --target linux-x64
.\rbplzCompile\artifacts\rbplzc.exe image .\rbplzCompile\examples\sample.rbplz -o sample.rbx
```

Imports are confined to the main source file's directory by default. Projects
that intentionally share source can provide an explicit wider root:

```powershell
.\rbplzCompile\artifacts\rbplzc.exe check .\project\main.rbplz --import-root .\project
```

Source, project, parser, and import limits can be reduced with
`--max-source-bytes`, `--max-total-source-bytes`, `--max-parse-depth`, and
`--max-import-depth`.

## Verification and security work

The full Windows verification command rebuilds the toolchain and runs the
maintained regression and hostile-input gates:

```powershell
.\rbplzCompile\scripts\verify-local.ps1
```

| Gate | Coverage |
| --- | --- |
| Language and packaging | Imports, dynamic values, functions, arrays, copy-on-write behavior, Windows execution, and Linux cross-packaging |
| Compiler security | Import confinement, source limits, parser limits, deterministic path handling, diagnostics, and 2,000 structured/binary mutations under ASan and UBSan |
| Bytecode security | Operand, reference, control-flow, and stack validation plus 10,000 deterministic RBX2/RBU3 mutations under ASan and UBSan |
| Memory safety | Allocation overflow, bounded containers, failure cleanup, copy-on-write stress, AddressSanitizer, leak detection, and UndefinedBehaviorSanitizer |
| Hot reload | Default-off behavior, endpoint permissions, authentication, partial I/O, timeouts, simultaneous updates, replay rejection, rollback, and atomic replacement |
| Language hygiene | Maintained source and user-facing text are checked for English-only content; compiler implementation files are checked to remain C rather than C# |

Compiler outputs are written through same-directory temporary files and then
atomically replaced. Malformed candidates do not replace the last valid output
or active function set.

## Authenticated hot reload

Production packages expose no update endpoint. Hot reload requires an explicit
`--hot-reload` build and a fresh 256-bit token shared by the runtime and watcher.
RBU3 updates carry expected function fingerprints, reject stale or replayed
replacements, and install a complete validated function set atomically.

```powershell
$bytes = New-Object byte[] 32
$random = [Security.Cryptography.RandomNumberGenerator]::Create()
$random.GetBytes($bytes)
$random.Dispose()
$env:RBPLZ_UPDATE_TOKEN = -join ($bytes | ForEach-Object { $_.ToString('x2') })

.\rbplzCompile\artifacts\rbplzc.exe build .\rbplzCompile\examples\hot_reload.rbplz --hot-reload -o hot-reload.exe
.\hot-reload.exe
.\rbplzCompile\artifacts\rbplzc.exe watch .\rbplzCompile\examples\hot_reload.rbplz
```

The token must not be stored in source, scripts, logs, or version control.
Function bodies can be replaced while a program is running; top-level code,
globals, function names, and parameter lists still require a restart.

## Repository structure

```text
rbplzCompile/
|-- src/native/        C17 compiler, frontend, image codec, runner, and runtime
|-- tests/             Language fixtures and native security test harnesses
|-- examples/          Small RBPLZ programs, including hot reload
|-- scripts/           Toolchain installation, builds, verification, and benchmarks
|-- docs/              Format specifications, threat model, audit reports, and roadmap
|-- LANGUAGE.md        Current language reference
`-- README.md          Project overview and operating instructions
```

The core implementation is separated by responsibility:

- `rbplz_frontend.c` loads the confined source graph and emits bytecode.
- `rbplz_core.c` provides shared storage, image encoding, decoding, and validation.
- `rbplz_compiler.c` implements the command-line compiler, packaging, watch mode,
  and atomic output handling.
- `rbplz_runner.c` loads the embedded program image and initializes execution.
- `rbplz_runtime.c` implements dynamic values, the interpreter, resource limits,
  and authenticated local updates.

## Current engineering status

The Windows compiler, runtime, packaging, sanitizer, mutation, and hot-reload
gates pass locally. Linux compiler and program artifacts are cross-built and
their format is checked, but they have not yet been executed or sanitized on a
Linux host. Apple targets are outside the current scope.

RBX2 and RBU3 are validated but are not digitally signed at rest. Their fixed
mask is obfuscation, not encryption or authentication. The toolchain bootstrap
uses a pinned download URL but still needs checksum or signature verification.
Release signing, Linux execution evidence, cumulative runtime memory/time
budgets, and remote CI remain open work rather than completed claims.

## Documentation

| Document | Purpose |
| --- | --- |
| [Language reference](rbplzCompile/LANGUAGE.md) | Implemented syntax, values, operators, scope, and runtime behavior |
| [Bytecode format](rbplzCompile/docs/BYTECODE.md) | RBX2/RBU3 layout, validation rules, and compatibility contract |
| [Threat model](rbplzCompile/docs/THREAT_MODEL.md) | Assets, trust boundaries, confirmed findings, and resolution status |
| [Project instructions](rbplzCompile/docs/PROJECT_INSTRUCTIONS.md) | Compatibility, security, testing, and scope rules |
| [Future network plan](rbplzCompile/docs/FUTURE_NETWORK_PLAN.md) | Separate staged design; no network implementation is included here |
| [Phase 1](rbplzCompile/docs/PHASE_1_BASELINE.md), [2](rbplzCompile/docs/PHASE_2_MEMORY_HARDENING.md), [3](rbplzCompile/docs/PHASE_3_BYTECODE_SECURITY.md), [4](rbplzCompile/docs/PHASE_4_COMPILER_SECURITY.md), and [5](rbplzCompile/docs/PHASE_5_HOT_RELOAD_SECURITY.md) | Auditable history of baseline, hardening, bytecode, compiler, and hot-reload work |

The phase reports intentionally retain both resolved findings and remaining
limitations so that security progress can be reviewed against recorded evidence.
