# FreeBSD-X ABI & Versioning Policy

The platform exposes two independent ABI surfaces. They are versioned separately.

## 1. Library ABI — `libfreebsdx-ui`

The app-facing SDK (`libxkit` + `libxrender`, bundled) ships as a versioned
shared library: `libfreebsdx-ui.so.<soversion>` with `SONAME` set, defined in
`build/meson.build` via `version` + `soversion`.

**Compatibility model: source/rebuild compatibility, not binary C++ ABI.**
C++ ABI stability across compilers/STL versions is not guaranteed. Apps are
rebuilt against each SDK release. `soversion` is bumped so that a stale app
binary fails to load *loudly* rather than crashing subtly.

- **soversion (major)** — bump on any breaking change to a public header:
  removed/renamed symbol, changed function signature, changed public struct
  layout, changed virtual table.
- **minor/patch** — additive-only changes (new functions, new non-virtual
  members appended, bug fixes).

Public headers are the installed trees only (`sdk/xkit/include`,
`sdk/xrender/include`, `include/shared`, the app-facing subset of
`core/xserver/include`). Anything not installed is private and may change freely.

## 2. Wire protocol ABI — `include/shared/protocol.h` (+ `xsessiond_protocol.h`)

The runtime contract between apps, the compositor, and services over the XBus
SEQPACKET transport. `protocol.h` includes its parts in `include/shared/protocol/`:
`core.h` (surfaces, input, the XBus message and the frozen layouts) and one
header per domain of services (`audio.h`, `network.h`, `system.h`, …). A shipped app binary must interoperate with a *future*
compositor, so this surface is the stricter of the two.

Rules:
- **Fixed-size records.** Every message is a fixed-layout struct. Sizes/offsets
  are frozen by `static_assert` (enforced in `core/xserver/tests/unit/protocol_test.cc`).
  A layout change is a **build failure**, not a silent field break.
- **Append-only.** Opcodes and enum values are never renumbered or reused;
  new ones are appended. Struct fields are never reordered or resized within a
  protocol major; use reserved payload space for growth.
- **Versioned handshake.** The connection handshake negotiates
  `kXBusProtocolVersion`. A mismatch fails closed with a defined error (the model
  `xsessiond_protocol.h` already uses via `kVersion`), never silent corruption.

Bump the protocol major only when the wire format changes incompatibly; prefer
additive opcodes/services instead.
