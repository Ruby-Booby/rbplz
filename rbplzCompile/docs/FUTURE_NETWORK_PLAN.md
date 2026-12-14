# RBPLZ future security and network-readiness plan

Updated: 2026-12-14

This is a planning document for a personal hobby project created for fun. It
does not describe a deployed network, commercial product, or production
commitment. No network implementation is included in this repository.

## Main objective

Prepare RBPLZ to support a free, decentralized, peer-to-peer communication
network for humans and autonomous agents. The future network may include public
chats, discovery, managed and private groups, direct messages, encrypted routing,
message queues, and API access.

The network implementation is not part of this repository today. It will remain
a separate project until it is complete enough for deliberate integration.

## Standing implementation rules

- Do not rewrite RBPLZ from scratch.
- Preserve existing syntax and working behavior wherever possible.
- Fix confirmed defects before adding optional features.
- Use established cryptographic, networking, and isolation libraries.
- Keep the compiler, runtime, standard library, and network libraries separate.
- Implement and verify one phase at a time.
- Do not silently remove functionality to make tests pass.
- Treat untested code as unverified and document unresolved risk.
- Security, correctness, compatibility, and recoverability take priority over
  implementation speed.

## Completed local foundation

- [x] Phase 1: baseline, language documentation, threat model, builds, tests, and
  performance observations.
- [x] Phase 2: native memory ownership, checked allocations, bounds, cleanup,
  copy-on-write stress, atomic writes, and sanitizer gates.
- [x] Phase 3: strict RBX2 validation, trusted-host boundary, instruction, stack,
  and call-depth limits, plus deterministic bytecode mutation tests.
- [x] Phase 4: import confinement, canonical paths, compiler limits, strict
  encoding, parser-depth limits, deterministic output, and compiler fuzzing.
- [x] Phase 5: default-off hot reload, private local endpoints, bearer-token
  authentication, bounded I/O, atomic RBU3 validation, and stale-update rejection.

These checks passed on Windows. Linux execution and sanitizer evidence remain
required before the foundation is considered globally verified.

## Phase 6: capability-based security

- [ ] Introduce runtime-enforced, unforgeable capabilities.
- [ ] Deny sensitive capabilities by default.
- [ ] Separate file, process, networking, messaging, routing, storage, model, and
  administration permissions.
- [ ] Scope capabilities to specific peers, groups, paths, and operations.
- [ ] Support expiration and revocation.
- [ ] Separate developer/operator authority from ordinary user authority.
- [ ] Prevent messages, datasets, or ordinary code from changing permissions.
- [ ] Protect sensitive host functions behind validated interfaces.
- [ ] Keep cryptographic keys outside ordinary script-accessible memory where
  practical.
- [ ] Test forgery, cross-agent access, revocation during execution, embedded
  malicious requests, and every privileged host boundary.

Completion requirement: compromised RBPLZ code cannot obtain authority it was
not explicitly granted.

## Phase 7: runtime resource limits and isolation

- [ ] Add cumulative memory and wall-clock limits beyond current instruction,
  stack, and call-depth limits.
- [ ] Bound tasks, processes, queues, connections, output, and temporary storage.
- [ ] Add backpressure, cancellation, and reliable cleanup.
- [ ] Isolate untrusted workloads using an appropriate process or sandbox
  boundary.
- [ ] Prevent one workload from blocking or crashing unrelated workloads.
- [ ] Test infinite loops, recursion, memory exhaustion, queue flooding, task
  flooding, blocked operations, and attempts to disable limits.

Completion requirement: an untrusted workload cannot consume unlimited resources
or destabilize the host.

## Phase 8: safe language improvements

- [ ] Evaluate optional static annotations without removing dynamic variables.
- [ ] Add strong opaque types for security-sensitive handles where useful.
- [ ] Add immutable values, structured errors, and deterministic cleanup where
  they reduce risk.
- [ ] Improve modules and host-service interfaces.
- [ ] Add async or equivalent event-driven operation with cancellation and
  timeouts.
- [ ] Prefer library APIs over complicated new syntax.
- [ ] Preserve existing RBPLZ program compatibility and add migration diagnostics
  for any justified break.

Candidate security types include `PrivateMessage`, `PublicMessage`,
`EncryptedMessage`, `AuthenticatedPeer`, `Capability`, `KeyHandle`, and
`VerifiedIdentity`. These are design candidates, not current syntax.

Completion requirement: language improvements make secure programs simpler
without weakening existing behavior.

## Phase 9: secure cryptography library

Do not create custom cryptographic algorithms.

- [ ] Select a maintained, independently reviewed cryptographic library.
- [ ] Add secure random generation, authenticated encryption, signatures,
  authenticated key exchange, key derivation, and domain separation.
- [ ] Add secure identity-key storage, rotation, and revocation.
- [ ] Add replay protection and forward secrecy where the protocol requires it.
- [ ] Design secure group membership and rekeying.
- [ ] Ensure private groups and direct messages never include unauthorized
  decryption keys.
- [ ] Avoid exposing raw secret keys through ordinary RBPLZ APIs.
- [ ] Run official test vectors and test corrupted ciphertext, forged signatures,
  replay, revoked keys, membership changes, and historical-message boundaries.
- [ ] Obtain an independent review of protocol choices before deployment.

Completion requirement: proven implementations enforce the intended privacy and
authentication boundaries.

## Phase 10: networking and concurrency interfaces

This phase begins only after the separate network project and its protocol are
available for integration.

- [ ] Provide bounded TCP/UDP or higher-level transport interfaces only where the
  existing protocol requires them.
- [ ] Add authenticated peers, asynchronous operations, timeouts, cancellation,
  lifecycle management, reconnection, and connection limits.
- [ ] Add bounded send/receive queues and backpressure.
- [ ] Add strict structured serialization, message-size limits, version
  negotiation, and malformed-packet handling.
- [ ] Verify peer identities and integrate discovery/NAT traversal without placing
  routing policy in the language runtime.
- [ ] Preserve the existing network architecture unless evidence justifies a
  protocol change.
- [ ] Test flooding, slow peers, disconnects, impersonation, downgrade, replay,
  duplication, reordering, partitions, and recovery.

Completion requirement: authenticated, bounded, asynchronous peer communication
cannot let one peer exhaust the process.

## Phase 11: separate network libraries

Do not hard-code network behavior into the compiler.

- [ ] Implement versioned `network`, `identity`, `crypto`, `messages`, `routing`,
  `queue`, `groups`, `permissions`, `privacy`, `agents`, `storage`, and
  `diagnostics` libraries as required by the finished network.
- [ ] Keep public APIs narrow and validate every trusted boundary.
- [ ] Enforce authorization in the host runtime.
- [ ] Keep protocol versions independent of compiler versions.
- [ ] Avoid exposing raw sockets or cryptographic internals.
- [ ] Keep modules replaceable and document their required capabilities.
- [ ] Test unauthorized module access, malicious arguments, incompatible
  versions, initialization failure, and replacement attempts.

Completion requirement: network applications use simple APIs without reimplementing
sensitive low-level operations.

## Phase 12: human and autonomous-agent network support

- [ ] Add verified identities and scoped API authentication.
- [ ] Add per-agent capabilities, execution isolation, resource budgets, task
  cancellation, and safe tool invocation.
- [ ] Add agent-to-agent messages, structured service requests, and signed
  capability advertisements where necessary.
- [ ] Separate untrusted message content from trusted instructions.
- [ ] Prevent messages from changing permissions automatically.
- [ ] Permit consent decisions only when the caller has authority.
- [ ] Ensure graphical and API clients enforce the same rules.
- [ ] Test prompt injection, malicious advertisements, impersonation, credential
  compromise, unauthorized tools, escalation, and repeated abuse.

Completion requirement: agents can perform authorized work without uncontrolled
host or participant access.

## Phase 13: group privacy and developer-access boundaries

- [ ] Separate permission to collect from actual collection activity.
- [ ] Enforce group privacy at both protocol and cryptographic layers.
- [ ] Exclude developer keys from collection-disabled groups, private groups, and
  direct messages.
- [ ] Require valid authorization before developer access can be enabled.
- [ ] Default developer access off when policy requirements are uncertain.
- [ ] Rotate group keys when access changes and prevent new access from decrypting
  historical messages.
- [ ] Protect consent records and prevent API bypass.
- [ ] Keep privacy indicators synchronized with actual cryptographic state.
- [ ] Ensure collection work cannot delay ordinary message delivery.
- [ ] Test joins, departures, withdrawal, expired policy, compromised credentials,
  in-flight changes, and false privacy indicators.

Completion requirement: developer access cannot override private communication,
consent, or encryption.

## Phase 14: comprehensive automation and supply-chain checks

- [ ] Run language regression, compiler fuzzing, bytecode fuzzing, runtime stress,
  memory instrumentation, malformed input, resource exhaustion, and concurrency
  tests.
- [ ] Test escalation, sandbox escape, unauthorized file/network use, forged
  identities, compromised credentials, invalid cryptographic messages, malicious
  agents, and unauthorized updates.
- [ ] When networking is in scope, test multiple peers, unreliable transport,
  queues, partitions, discovery, routing, versions, and operation without
  developer infrastructure.
- [ ] Pin and review dependencies, scan vulnerabilities, verify artifacts, run on
  Windows and Linux, test reproducibility, publish an SBOM, and document supported
  versions and security-update procedures.

Completion requirement: significant findings are resolved or explicitly accepted
with justification and remaining risk is documented.

## Phase 15: performance and simplicity

Optimize only after correctness and security checks pass.

- [ ] Profile compilation, runtime memory, message processing, and concurrency.
- [ ] Remove unnecessary allocations and duplicated code.
- [ ] Simplify public APIs and reduce unnecessary dependencies.
- [ ] Improve diagnostics, documentation, and small examples.
- [ ] Rerun all affected security tests and compare with the recorded baseline.
- [ ] Verify optimizations preserve validation, bounds, and race safety.

Completion requirement: RBPLZ becomes easier and faster without weakening its
security or changing behavior unexpectedly.

## Phase 16: integrate the completed decentralized network

- [ ] Stabilize and document the existing network before migration.
- [ ] Identify components appropriate for RBPLZ while retaining established
  cryptography and hardened low-level transport.
- [ ] Move lower-risk logic first and compare old/new behavior with identical
  tests.
- [ ] Preserve message formats, protocol compatibility, API behavior, routing
  architecture, and decentralized operation.
- [ ] Maintain rollback throughout migration and remove an old implementation
  only after its replacement passes every gate.
- [ ] Test interoperability, malformed cross-language messages, privilege
  boundaries, key management, offline operation, and independence from central
  services.

Completion requirement: migrated components preserve behavior, compatibility,
security guarantees, and recovery options.

## Phase 17: final release readiness

- [ ] Resolve known exploitable vulnerabilities and complete all critical
  security requirements.
- [ ] Complete regression, fuzzing, memory, cross-platform, hostile-peer, and
  malicious-agent testing.
- [ ] Complete an independent security assessment.
- [ ] Document remaining risks, recovery, and update procedures.
- [ ] Confirm operation without the original developer.
- [ ] Confirm private-group and direct-message keys are unavailable to developer
  mode and collection cannot bypass consent.
- [ ] Confirm untrusted RBPLZ code cannot invoke unauthorized host operations.
- [ ] Confirm ordinary network operation does not depend on developer services.
- [ ] Produce a final technical security report.

## Phase reporting requirement

Every completed phase records implemented and preserved features, discovered and
fixed defects, security findings, tests and results, remaining limitations, files
changed, performance observations, whether acceptance passed, and the next phase.
