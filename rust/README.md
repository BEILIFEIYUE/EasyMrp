# Rust core rewrite — rdynarmic backend notes

Status: **integrated into the v2.0.0+ dev builds (current v2.0.4-dev.12).** The aarch64 package builds
`rust/core` as a static library and links it into `bin/easy-mrp`; the rdynarmic
A32 JIT is the sole CPU backend since v2.0.4. The Unicorn backend, headers,
`libunicorn.so.2` and its licence were removed; no fallback library is linked
or bundled. The v2.0.3 build remains the last dev build that still shipped the
legacy fallback (spare).

## Direction

The user asked to roll back the heavy `libdynarmic`/libLLVM package and rewrite the
core runtime (and later the surrounding runtime pieces) in Rust for handheld speed.
This directory is the start of that work.

Rejected / measured on the actual R36S:

1. **Native ARM32 helper** — a statically linked Rust ARMv7 helper embedded in an
   aarch64 probe was uploaded to the device. `Command::new(...).output()` returned
   `Exec format error (os error 8)`: this kernel/userland cannot start AArch32
   processes. Do not base the rewrite on in-process ARM32 native execution.
2. **C++ Dynarmic 6.4.5 via Debian libs** — the original package failed to start
   because `libLLVM-14.so.1` and its transitive libraries were missing. Bundling
   the complete chain (~169 MB installed) let a local probe launch and run for
   ~52 s on the R36S, but the user reported it was still far too laggy to start.
   That experiment was withdrawn (never uploaded to Gizlet) and all its artifacts
   were removed. Do not retry it.

## Selected execution candidate: rdynarmic

[`rdynarmic`](https://github.com/vricosti/ruzu-emu/tree/main/src/rdynarmic) is a
**pure-Rust port of Dynarmic** with an AArch32 frontend and an **AArch64 host JIT
backend**. Its only ARM64-backend runtime dependencies are small Rust crates
(`bitflags`, `log`, `thiserror`, `libc`, `hashbrown`) plus [`rhazel`](https://github.com/vricosti/rhazel),
a Rust AArch64 assembler. There is no LLVM, libstdc++, libgcc_s, libfmt or C++
ABI in this route.

Vendored source (pinned for reproducibility):

- `vendor/rdynarmic/` — from `vricosti/ruzu-emu` main commit
  `9c0d1f4c8893a738a8b3296eb37bfe0b062eaf19` (2026-12-10), path `src/rdynarmic/`.
  License: GPL-3.0-or-later (see `vendor/rdynarmic/LICENSE`); upstream C++ Dynarmic
  is BSD-2-Clause, the Rust port carries the ruzu project licence.
- `vendor/rhazel/` — from `vricosti/rhazel` main commit
  `5d2e49e0ac5f24da800b7ca54b4bd7d520816118` (2026-09-13). License:
  GPL-2.0-or-later.
- The vendored `rdynarmic/Cargo.toml` uses the local `../rhazel` path and omits the
  x86-64-only `rxbyak` path dependency. This prototype targets **aarch64** hosts;
  x86-64 JIT backends are out of scope here. Add licence notices before shipping.

## Device benchmark

`rust/jit_probe/src/main.rs` builds a minimal A32 JIT loop:

```
subs r0, r0, #1
bne  .-8
b    .
```

It sets `r0 = u32::MAX`, runs until a tick budget expires, and uses the same
`UserCallbacks`/JIT configuration style as rdynarmic's A32 tests (arch v7, ARMv7
host JIT, 16 MB code cache, cycle counting on). The aarch64 binary writes its result
to `/home/mythroad/rdynarmic-bench-result.txt`.

Toolchain used on the workstation (under ignored `.tools/`): Rust 1.100.1,
GNU-host toolchain to get a usable native linker for proc-macro build scripts,
`aarch64-unknown-linux-musl` target for the device binary:

```powershell
$env:RUSTUP_TOOLCHAIN = 'stable-x86_64-pc-windows-gnu'
$env:RUSTFLAGS = '-C target-feature=+crt-static'
$env:CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER = 'rust-lld'
cargo build --release --target aarch64-unknown-linux-musl --manifest-path rust/jit_probe/Cargo.toml
```

An `.cargo/config.toml` in the ignored cargo home was pointed at the rsproxy sparse
index because direct crates.io was slow. The probe was installed temporarily on the
physical R36S through the authenticated LAN remote console
(`http://192.168.1.7/`), launched, result read from `/home/mythroad`, then the device
was restored to working EasyMrp 1.8.1.

Actual R36S (`Game Console R36S V30`, `Linux 7.1.2-gizlet-r36s`, Launcher v0.21.1,
Runtime r1-3b4b1f38) results:

| Path | Budget | Elapsed | Throughput | Notes |
| --- | ---: | ---: | ---: | --- |
| Rust `rdynarmic` A32 JIT | 4,000,000 ticks | 50,333 µs | 79.47 MIPS | warm-up JIT; construction 653 µs |
| Rust `rdynarmic` A32 JIT | 40,000,000 ticks | 303,876 µs | **131.63 MIPS** | construction 2,073 µs; `r0=0xFECED2FF` |
| C Unicorn 2, same loop | 40,000,000 instructions | 1,523,149 µs | **26.26 MIPS** | `uc_emu_start=0`, `r0=0xFECED2FF` |

The same final `r0` confirms both ran the same number of loop iterations. The Rust
JIT is about **5.0×** faster on this synthetic loop, and its construction cost is
milliseconds, not a 169 MB LLVM load. This is strong candidate evidence, **not**
end-to-end MRP performance: a real MRP still needs to be run through the full
memory/bridge/bridge-hook path before any speedup or startup claim is made.

## Integration (v2.0.0)

- `rust/core` exports `arm_runtime_create_dynarmic(GuestMemory*)` and implements
  the existing `ArmRuntimeOps` ABI; from v2.0.4 `src/vmrp.c` always uses it as
  the sole CPU backend (the former Unicorn fallback has been removed).
- Guest memory/page table, code invalidation, SVC returns, ticks and the bridge
  hook table semantics follow the old C++ wrapper. Bridge hooks are handled
  without `NoExecuteFault`: `memory_read_code` returns a synthetic SVC at a hook
  address, and `call_svc` invokes the C bridge synchronously and clears rdynarmic's
  SVC halt bit so execution stays inside the current JIT run.
- While a JIT run is active, runtime reg/mem ops access the JIT state through raw
  pointers (no `&mut Backend` alias to a live `A32Jit`). Deferred code-cache
  invalidations are applied before the next run. When a write to an executable
  page raises USER_DEFINED1 with no stop reason, the outer `op_run` loop must
  apply the queued invalidations and resume; treating it as a fatal stop broke
  non-dsm MRPs that load/patch executable code (fixed in v2.0.2).
- **Thumb16 SUB SP decoder fix (v2.0.3):** ADD/SUB (SP plus/minus immediate)
  both use bits[11:8]=0000; bit7 selects the operation. `decoder_thumb16.rs`
  previously classified only bits[11:8], so every `SUB SP,#imm` decoded as
  `ADD SP,#imm`. That shifted SP the wrong way, corrupting function epilogues
  and making `pop {..., pc}` load garbage (observed 剑侠春秋-v1006 jumping to
  0xc07c60c4). Fixed by selecting `AddSpT2`/`SubSp` from bit7, with a decoder
  regression test. The v2.0.2 per-program Unicorn fallback policy was removed in v2.0.3, and
  v2.0.4 removes the Unicorn backend entirely: all MRPs use the Rust JIT and
  no fallback library is linked or bundled. Device probe after the fix: all 8 non-dsm_gm MRPs
  (2 installers + 6 games) had `started=1`, `screen=1`, empty toast.
- **Failure lock reset:** a fatal VM error can longjmp out of a bridge callback
  while its spinlock is held. `bridge_reset()` now reinitialises that spinlock,
  so returning to the library and starting another MRP cannot deadlock. With
  the old decoder intentionally restored, the probe showed 6 consecutive failed
  starts returning to the library with a toast while all 8 attempts completed.
- **Required vendor fix:** rhazel's `flush_instruction_cache` was a no-op outside
  macOS. On Linux AArch64 the JIT now performs `DC CVAU`/`DSB ISH`/`IC IVAU`/`DSB ISH`/`ISB`
  (`rust/vendor/rhazel/src/block_of_code.rs`). Without this, the R36S executed
  stale/partially-written JIT code and crashed with random SIGILLs.
- `scripts/dev.py::compile_aarch64` builds `rust/core` with Cargo for
  `aarch64-unknown-linux-gnu`, then links the static archive (plus `-lgcc_s`) into
  the app. Inputs are pinned by `rust/core/Cargo.lock`; let `dev.py` use the local
  `.tools` Rust toolchain if present.
- Real-device probe evidence (`.tools/easymrp-rustcore-icache18.gzl`, version
  1.9.4-rustcore.18, not a published package): after the icache fix, an auto-started
  `dsm_gm` run accumulated `runs=64` and then `runs=128`, `total_ns≈3.06 s`
  (~23.9 ms/run average including startup), with no new crash marker. Probe-only
  file logging and autostart hooks were removed from the final build; final dev
  verification is recorded in the project README/release notes.


### v2.0.6 internal-MRP-switch performance fixes

- The ARM64 port of `BlockRangeInformation` now removes range records whose basic blocks were invalidated, and merges/sorts a batch of invalidation ranges before scanning. Upstream kept stale range records forever (an efficiency TODO); in a long game session with repeated app switches, every code invalidation scanned an ever-growing list of dead intervals. `A32AddressSpace::clear_block_ranges()` also clears the records when the whole code cache is cleared, matching the x64 backend.
- `Shared::hook_pages` is a one-bit-per-page bitmap. `memory_read_code` fetches outside hook pages no longer take the hooks mutex or linearly scan the several hundred bridge hooks. This shortens JIT translation when dsm_gm loads a new in-VM MRP (and improves startup generally). The host notices a running program opening another `.mrp` at `mr_open`/`mr_getLen` and paints the “正在切换程序…” overlay before the synchronous load; the replacement MRP’s first `guiDrawBitmap` clears it.

The reproducible microbench probes remain under `rust/jit_probe` and `.tools`;
the final production path is `scripts/dev.py package aarch64-unknown-linux-gnu`.
