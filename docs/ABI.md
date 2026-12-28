# FreeBSD-X ABI & Versioning Policy

The platform exposes two independent ABI surfaces. They are versioned separately.

## 1. Library ABI — `libfbx-ui`

The app-facing SDK (`libxkit` + `libxrender`, bundled) ships as a versioned
shared library: `libfbx-ui.so.<soversion>` with `SONAME` set, defined in
`build/meson.build` via `version` + `soversion`.

**Compatibility model: source/rebuild compatibility, not binary C++ ABI.**
C++ ABI stability across compilers/STL versions is not guaranteed. Apps are
rebuilt when `soversion` changes. `soversion` is bumped so that a stale app
binary fails to load *loudly* rather than crashing subtly.

- **soversion (major)** — bump on any breaking change to a public header:
  removed/renamed symbol, changed function signature, changed public struct
  layout, changed virtual table.
- **minor/patch** — additive-only changes (new functions, new non-virtual
  members appended, bug fixes).

**What an app can count on.** An app built with a release runs with every later one that has
the same soversion. It holds for what the public headers of xkit and x2d declare (the
reference page has them), but not for those the toolkit is made of (listed last there:
`render_node.h`, `element.h` and so on). x3d is built into each app, so it isn't concerned.

`scripts/sdk-abi.py` checks it, as the unit test "SDK promise": it compares the size and
members of each public class, the order of virtual functions and the functions the library
has with `scripts/sdk-abi.txt`, recorded at the last release. If it fails:

1. raise `soversion` and `version` in `build/meson.build`, once between two releases;
2. with the release, record: `python3 scripts/sdk-abi.py BUILD --record`, and commit it.

It can't see a function that keeps its shape and does something else.

Public headers are the installed trees only (`sdk/xkit/include`,
`sdk/xrender/include`, `include/shared`, the app-facing subset of
`core/xserver/include`). Anything not installed is private and may change freely.

The number is in the library file's own name too (`libfbx-ui.so.3.0.0`: `version`, raised with
`soversion`), so that a link an older package left can't lead an app to a library it wasn't
built for.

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
