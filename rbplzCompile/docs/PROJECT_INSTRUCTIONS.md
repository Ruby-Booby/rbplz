# RBPLZ project instructions

Updated: 2026-12-14

## Project status

RBPLZ is a personal hobby project created for fun. It is not a commercial,
employer-sponsored, or organization-owned project. These instructions describe
local engineering goals, not a production commitment.

## Objective

Maintain a fast, portable RBPLZ compiler and runtime that can later support the
separate decentralized network project through narrow, secure interfaces. Do not
rewrite working language features merely to prepare for future integration.

## Current repository scope

- `rbplzCompile` contains the portable C17 compiler, native runtime, language
  reference, tests, examples, security reports, and build scripts.
- The future decentralized network remains a separate project and must not be
  implemented in this compiler repository before that project is complete.
- Generated toolchains, caches, executables, logs, model state, credentials, and
  local policy data are not source artifacts and must not be committed.

## Language compatibility

- Preserve top-level execution, functions, dynamic variables, arrays,
  copy-on-write behavior, comparisons, loops, function values, imports, and
  zero-based string splitting.
- Numeric addition and string concatenation remain distinct operations. Invalid
  mixed-type operations fail instead of silently coercing values.
- Functions may read parameters and explicitly declared globals. Function-local
  values do not silently become global.
- Windows and Linux are supported targets. Apple targets remain out of scope.
- Packaged programs remain self-contained native executables where practical.
- Compiler, parser, image codec, runner, and native runtime implementation remain
  portable C17 and maintained text remains English.

## Security and design rules

1. Audit before changing and fix confirmed defects before optional features.
2. Work one security phase at a time with targeted, reviewable changes.
3. Preserve compatibility unless a documented security boundary requires a
   deliberate break.
4. Prefer established libraries for cryptography, networking, and isolation.
5. Enforce privileged operations at a trusted host boundary rather than in
   ordinary RBPLZ code alone.
6. Deny sensitive capabilities by default and keep policy separate from message
   content or downloaded data.
7. Run regression, hostile-input, sanitizer, and security tests appropriate to
   every phase.
8. Do not hide failures or claim that all defects have been eliminated.
9. Document changes, remaining risks, performance observations, and the next
   phase before proceeding.
10. Do not add decentralized networking here until the separate network project
    is complete and explicitly brought into scope.

## Current status

- Phases 1 through 5 pass their local Windows gates.
- Linux compiler and runner artifacts cross-build but have not been executed on
  this host.
- RBX2 and RBU3 remain unsigned at rest; release signing and key management are
  still future work.
- Local authenticated hot reload is a developer mechanism and is independent of
  the future network protocol.

The complete ordered work is maintained in
[FUTURE_NETWORK_PLAN.md](FUTURE_NETWORK_PLAN.md).
