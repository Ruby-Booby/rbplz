# RBPLZ bytecode format and validation

Updated: 2026-11-24

## Compatibility contract

The native compiler emits program images with the `RBX2` outer header and
function-update packets with the `RBU3` outer header. All fixed-width integers
and IEEE-754 values are little-endian. A decoder must reject an unknown header,
an unsupported version, a length mismatch, trailing data, a non-canonical
string length, or a value above the documented limits.

Changing the meaning, order, or encoding of an existing field requires a new
outer header and format version. New decoders may retain explicit support for an
older version, but must not guess a version from malformed data.

## Outer container

An RBX2 or RBU3 file contains:

1. Four ASCII bytes: `RBX2` for a program or `RBU3` for an update.
2. One signed 32-bit byte count for the protected payload.
3. Exactly that many payload bytes.

The payload is XOR-obfuscated with the fixed 32-byte image mask in
`rbplz_core.c`. This only makes the representation less readable. It is not
encryption, authentication, signing, or tamper protection.

## Primitive values

- `u8`: one unsigned byte.
- `i32`: one signed 32-bit little-endian integer.
- `f64`: one little-endian IEEE-754 binary64 value.
- `string`: a canonical unsigned 7-bit encoded byte count followed by exactly
  that many UTF-8 bytes. Embedded null bytes, invalid UTF-8, non-canonical
  lengths, and strings over 64 MiB are rejected.

Opaque identifiers are exactly 32 hexadecimal characters.

## RBX2 program payload

The unprotected RBX2 payload contains:

1. `i32` format version, currently `2`.
2. Program opaque identifier string.
3. Entry-function opaque identifier string.
4. `i32` global count.
5. `i32` function count.
6. Functions in ascending ordinal identifier order.

Each function contains:

1. Function opaque identifier string.
2. `i32` parameter count.
3. `i32` local count, including parameters.
4. `i32` constant count followed by constants.
5. `i32` instruction count followed by instructions.

Each constant begins with a `u8` kind:

- `0`: arbitrary-precision integer stored as a canonicalizable decimal string.
- `1`: finite `f64` decimal value.
- `2`: UTF-8 string.
- `3`: Boolean stored as one byte, exactly `0` or `1`.
- `4`: opaque function identifier string.

Each instruction contains a `u8` opcode, two `i32` operands, and three `i32`
source fields: file identifier, one-based line, and one-based column. Operand
meaning is defined by `RbOpCode` in `rbplz_core.h`.

## RBU3 update payload

The unprotected RBU3 payload contains:

1. `i32` update marker `0x55584252`.
2. Target program opaque identifier string.
3. `i32` replacement-function count.
4. For each replacement, a 64-character SHA-256 fingerprint of the function
   version the sender expects to replace.
5. The replacement function in the same encoding used by RBX2.

An update is not independently executable. The runtime validates every
replacement against the currently loaded program. It rejects duplicate or
unknown function identifiers, entry-function replacement, parameter-count
changes, stale expected fingerprints, invalid references, malformed control
flow, and invalid stack effects. All replacements are validated before any are
installed.

RBU3 is transported only through an explicitly enabled local developer endpoint.
The runtime requires a 32-byte bearer token supplied as exactly 64 hexadecimal
characters in `RBPLZ_UPDATE_TOKEN`. The token also contributes to an unguessable
endpoint name. Windows restricts the pipe to Local System and its owner and
rejects remote clients. Unix creates its socket with mode `0600`. This transport
authentication is separate from the RBU3 file format.

## Validation before execution

The native runtime requires all of these conditions before code can run:

- Counts and allocation sizes are within fixed limits.
- Program, entry, function, and referenced-function identifiers are valid.
- Every constant kind and value is valid; decimal values are finite.
- Every opcode is supported and every used or unused operand has the required
  form.
- Local, global, constant, slot, function, and intrinsic references exist and
  have compatible arity.
- Every jump lands on an instruction in the same function.
- All reachable paths have sufficient stack values and merge with identical
  stack depth.
- Execution cannot fall beyond the final instruction.
- Source locations are nonnegative and use one-based line and column values.

The native runtime defaults to 100,000,000 executed instructions, 1,024 nested
function calls, and 1,000,000 stack items per top-level run. Its API accepts
smaller limits.

## Security boundary

Ordinary native programs reject all privileged host intrinsics at execution
time. A known intrinsic name in valid bytecode therefore does not grant host
authority by itself.

RBX2 and RBU3 remain unsigned at rest. Validation prevents malformed execution,
and the local endpoint authenticates a live sender, but neither file format proves
who created stored bytes. Release signing and any optional signed-update mode
still require a reviewed key-management design and an established signature
library.
