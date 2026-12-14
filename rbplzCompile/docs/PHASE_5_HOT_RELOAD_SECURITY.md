# Phase 5: hot-reload security report

Updated: 2026-11-24

## Status

The complete local Windows build and regression gate passes. Native Windows hot
reload meets the Phase 5 local authorization requirement. The Linux compiler and
runner cross-build, but Linux endpoint behavior and permissions have not been
executed on this host. No remote networking, routing, messaging, or transport
protocol was added.

## Features implemented

- Production packages disable hot reload by default. `build --hot-reload` is an
  explicit developer opt-in encoded in the package footer.
- Opted-in runtimes and `watch` require `RBPLZ_UPDATE_TOKEN` to contain exactly
  64 hexadecimal characters representing 256 bits.
- The local endpoint name includes the first 128 bits of SHA-256 over the token
  and program identifier, preventing unauthenticated processes from predicting
  the endpoint from the program identifier alone.
- The runtime compares supplied tokens in constant time and clears token buffers
  during cleanup.
- Windows pipes reject remote clients and use an explicit protected DACL granting
  full access only to Local System and the pipe owner.
- Unix sockets are created under a restrictive umask, set to mode `0600`, and
  removed during shutdown.
- Reads and writes handle partial transfers and use five-second request timeouts.
  Interrupted or stalled clients cannot block shutdown indefinitely.
- Endpoint startup failure stops opted-in execution instead of silently running
  without the requested developer endpoint.
- RBU3 update packets carry the expected fingerprint of every current function.
  A stale or replayed replacement is rejected after a newer version is installed.
- Replacement bytecode, function identity, arity, control flow, stack behavior,
  duplicate identifiers, target program, and entry-point restrictions are
  validated before the atomic replacement pass.
- Failed and partially valid multi-function updates preserve the last valid
  program state.

## Compatibility

Normal builds require no token and expose no update endpoint. Developer builds
must be rebuilt with `--hot-reload` and use the same token in the runtime and
watcher environment. The update packet header changed from RBU2 to RBU3 because
the expected-fingerprint field changes the format. RBX2 program images and RBPLZ
source syntax are unchanged.

## Tests executed

The dedicated Windows gate verifies:

- default packages are not marked for hot reload and run normally;
- opted-in runtimes and `watch` reject missing tokens;
- production execution exposes no endpoint;
- the pipe DACL contains only full-access Local System and owner entries;
- a wrong token is rejected even when the endpoint name is known;
- malformed, wrong-program, duplicate, entry-point, and mixed-validity packets
  are rejected;
- partial and stalled requests do not stop the endpoint;
- six simultaneous update clients produce exactly one accepted replacement and
  five stale rejections;
- replaying the accepted packet is rejected;
- valid authenticated replacement still works after interrupted requests.

The complete combined gate also passes:

- native compiler, language, packaging, import, and English-only tests;
- 2,000 deterministic compiler fuzz cases under AddressSanitizer and UBSan;
- native memory, failure-path, copy-on-write, AddressSanitizer, leak, and UBSan
  tests;
- 10,000 deterministic RBX2/RBU3 mutation rounds under sanitizers.

One combined-gate run reported a compiler-fuzzer process exit without a sanitizer
diagnostic. The identical binary, seed, paths, and 2,000 cases passed immediately
when rerun directly, passed through the standalone compiler-security script, and
then passed in a complete combined run. This is recorded as an intermittent host
or sanitizer-process failure rather than hidden.

## Remaining limitations

- Linux endpoint execution and permission tests remain unavailable on this host.
- RBX2 and RBU3 are not digitally signed at rest. No update-signing mode currently
  exists, so the plan's conditional signed-update test is not applicable yet.
- The environment token is a bearer credential. A process able to read or debug
  the authorized process can likely act with the same authority. Use a fresh,
  random token per developer session and do not store it in source or scripts.
- Release signing, key storage, rotation, and revocation require an established
  cryptographic library and belong to the later cryptography/supply-chain work.
- The workspace is not yet backed by a remote CI system, and Linux cross-builds
  have not been executed.

The Windows Phase 5 completion requirement passes. The global cross-platform
phase remains unverified until Linux execution evidence exists.
