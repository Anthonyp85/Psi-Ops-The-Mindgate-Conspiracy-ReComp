# CODE_REVIEW.md — External read-only review (Claude Code)

- **Reviewed at:** `v1.2.2` (`ff3b1d2`), 2026-11-27. First pass was at `v1.2.1` (`882a082`); every "verified" item below was re-read at `v1.2.2`.
- **Reviewer:** Claude Code, working in a separate git worktree on branch `claude/init-b2b832`.
- **Fixes:** `H1`, `H2`, `H4`, `H5` (PR #6, branch `claude/fix-review-high`: `f0f06c7`, `39c4502`) shipped in `v1.2.3` (`6d864f6`, see §3a). All remaining 20 verified findings from §4 (`H3` across D3D12 & Vulkan, `M1`–`M10`, `L1`–`L9`) plus the §7 CRI ADX hook calling-convention comments were committed on `main` in `18049d8`, runtime-verified across Windows x64 and Ubuntu 22.04 Linux, and shipped in `v1.2.4` (see §3b).
- **For:** whoever picks the project up next (Gemini / Antigravity on `main`, or a human).

## 1. What this session changed

| File | Change |
|---|---|
| `CLAUDE.md` | New. Claude Code's counterpart to `AGENTS.md` (commands, architecture, repo rules). |
| `CODE_REVIEW.md` | New. This file. |
| `handoff.md` | One appended section pointing here. |

That documentation commit (`3fd50d1`) touched nothing else. The follow-up fix branch `claude/fix-review-high` (PR #6: `f0f06c7`, `39c4502`) changed eight code files (listed in §3a) plus this file and `handoff.md` (**untouched by Claude's commits: `config/`, `patches/`, the SDK submodule, build scripts, and version strings**), and has since been runtime-verified across Windows x64 and Linux, fast-forward merged onto `main`, and released in `v1.2.3`.

## 2. How to read the findings

- **Verified** means "I read the code at `v1.2.2` and it does what the finding says". Nothing was built or executed, so no finding is reproduced at runtime.
- **Reported** means a reviewer sub-agent raised it and I did not confirm it myself. Treat as leads, not facts.
- SDK findings cite `XboxXBERecomp/…` paths in the patched tree. That tree was confirmed byte-identical to `patches/xboxxberecomp.patch` at `v1.2.2`. Fixing any of them means editing the SDK and re-exporting the patch (see `AGENTS.md` §4).
- Line numbers are for `ff3b1d2` and will drift.

## 3. Fixed by `v1.2.2`

| Earlier finding | Status |
|---|---|
| File browser crash on non-ACP filenames; disc path stored in the wrong encoding (`file_browser_ui.cpp`, `launcher_ui.cpp`) | Fixed: `app::PathToUtf8` / `app::Utf8ToPath`, `error_code` iteration, `try/catch`. |
| Temporal motion vectors built from transposed matrices (`upscaler_spatial.cpp` `kTemporalPrepHlsl`) | Fixed: `row_major float4x4 CurVpInv/PrevVp` at `:351-352`. |

The remaining two host-path `.string()` calls noted during the `v1.2.2` review (`src/common/ui_common.cpp:792` and `:798`, `L9`) were replaced with `app::PathToUtf8(...)` in `v1.2.4` (`18049d8`, see §3b).

## 3a. Fixed on `main` in `v1.2.3` (PR #6: `f0f06c7`, `39c4502`)

| ID | What was wrong | Change | Files |
|---|---|---|---|
| H1 | F1 overlay Controls tab re-locked its own non-recursive mutex: `DrawControlsSettingsPanel` held `st.lock` while calling `app::Save()`, which reaches `mkb::SaveSettings` and locks it again. | The panel now takes a `std::unique_lock` and releases it before `app::Save()`. The F1 overlay passes `auto_save = false` and lets its own `if (dirty) app::Save()` do the single save, so a change no longer writes `settings.toml` twice in one frame (PR review follow-up). | `src/common/mkb_input.cpp`, `src/common/settings_ui.cpp` |
| H2 | Self-update skipped the hash check when the release asset had no digest, then reported "staged and verified". | `StartDownloadAndStageUpdate()` refuses up front when the digest is empty (error state, message points to the release page), and the worker's check is now unconditional. | `src/common/update_checker.cpp` |
| H4 | Win64 CI passed when `release.bat` failed, because cmd ignores a failed `call` and the audit fell back to an unpacked check. | `call release.bat --skip-build || exit /b 1`; new opt-in `--require-archives` audit flag (used by CI) makes a missing zip fail Gate 4. Without the flag the audit behaves as before. | `.github/workflows/build.yml`, `tools/audit_release.py` |
| H5 | Zero-gated perf counters were read with `.get(key, 0)`, so a missing key passed; `--rec` passed `--replay`, which the runtime ignores. | Missing zero-gated counters are recorded and fail strict (`post`) runs; flag renamed to `--replay-input`. | `tools/test_m4_perf.py`, `tools/test_shader_precompile.py`, `tools/test_real_upscalers.py` |

Dual-platform runtime verification completed prior to fast-forward merge onto `main` and `v1.2.3` release (Windows x64 D3D12 + Ubuntu 22.04 Linux Vulkan 1.2, `GLIBC <= 2.35`):

- **Builds & SDK parity (`39c4502`):** `headers-only-win`, `release`, `debug`, `headers-only-linux`, and `linux-release` (`GLIBC <= 2.35`, freestanding `libPsiOps.so` `NEEDED = []`) all built cleanly (`exit 0`), with `XboxXBERecomp` byte-identical to pure-LF `patches/xboxxberecomp.patch` (`1,254,177` B, `0` CR bytes).
- **H1 & H2 live UI and updater verification (`5/5 PASS` on Win64 + `5/5 PASS` on Linux):** Live in-game `F1` overlay Controls-tab input-mode, sensitivity-slider, and key-rebind changes saved once without mutex re-lock or deadlock and persisted identically across clean exit and restart; Pre-Game Launcher Controls-tab edits saved and launched into live gameplay; unconfigured Launcher exit preserved `zero_settings_write=true`; a mock update archive with a valid FIPS 180-4 SHA-256 digest staged and verified cleanly, while both empty `""` and omitted `digest` fields were refused up front in `UpdateState::Error` with zero staged files.
- **H4 archive enforcement & 7-gate release audit:** Negative `--ci --require-archives` checks against an empty `dist` directory failed Gate 4 (Win64) and Gate 5 (Linux) with `exit 1` as expected; positive `--ci --require-archives` checks passed `4/4` (`exit 0`), and all `7/7` `tools/audit_release.py` gates (`Gates 1, 2, 2b, 3, 4, 5, 6`) passed.
- **H5 strict telemetry, `--rec` replay & full regression suites (`100% PASS` on Win64 & Linux):** `tools/test_m4_perf.py --mode post` (`0` missing zero-gated metrics), `tools/test_shader_precompile.py` (`2/2` Win64 + `2/2` Linux, `0` mid-game compiles/PSOs, `0` missing `shaders.*` keys), `tools/test_real_upscalers.py --rec` (`--replay-input` replayed `.rec` and exited `0`), `tools/test_m2_gameplay.py --runs 1 --require-speed-ratio`, `tools/test_m3_mkb.py`, `tools/test_m3_replay.py` (`8/8` Win64 + `8/8` Linux deterministic `.rec` replays PASS), `tools/test_m5_ux.py --skip-unpacked-compile` (`4/4` Win64 + `4/4` Linux), and `tools/test_issue2_unicode_and_options.py` (`3/3` Win64 + `3/3` Linux).

Behaviour changes to be aware of: a release whose asset has no `digest` in the GitHub API response can no longer be self-installed (H2), and `test_real_upscalers.py --rec` now really replays the recording and exits when it ends (H5).

## 3b. Fixed on `main` in `v1.2.4` (`18049d8`: `H3`, `M1`–`M10`, `L1`–`L9` & §7 comments)

| ID | What was wrong | Change | Files |
|---|---|---|---|
| H3 | Window resize updated `render_w_`/`render_h_` inside `ResizeSwap()`, causing `ApplySettings()` to compute `size_changed == false` and skip target clearing, scale updates, and upscaler history reset (both D3D12 and Vulkan). | Added `swap_resized_` on both `D3D12Backend` and `VulkanBackend`. `ResizeSwap()` updates only presentation viewport extents (`vp_x_/vp_y_/vp_w_/vp_h_`) via temporaries so `render_w_`/`render_h_` stay consistent with in-flight `targets_` during `Present()`, and sets `swap_resized_ = true`. `ApplySettings()` consumes `swap_resized_` into `size_changed`, guaranteeing `Flush()`, temporal aux teardown, `targets_.clear()`, `scale_x_/scale_y_/scale_` updates, and `upscaler_->ResetHistory()` + `Prewarm(...)` on every resize. | `XboxXBERecomp/runtime/gpu/d3d12.cpp`, `XboxXBERecomp/runtime/gpu/vulkan.cpp` |
| M1 | D3D12 `ps_fsr1_rcas` bright-edge limiter used `rcp(max(4.0 * mn4 - 4.0, -1e-5))`, clamping negative denominators to `-1e-5` and disabling `hitMax`. | Changed `max` to `min` (`rcp(min(4.0 * mn4 - 4.0, -1e-5))`, matching `upscaler_vulkan.cpp` and AMD reference RCAS) and bumped pipeline library key to `L"upscale_fsr1_rcas_v2"` so existing `psos_*.bin` caches store and warm-load cleanly. | `src/upscale/upscaler_spatial.cpp` |
| M2 | `ShouldBypassMkb()` covered replay and autotest only, leaving M&K hooks active during `--record-input`. | `ShouldBypassMkb()` now returns `IsRecordActive() || IsReplayActive() || input::AutotestActive()`, `EnsurePlayerPortBound` gates `mkb_owns` on `!input_rec::ShouldBypassMkb()`, and `--state-log` records `mkb_hook_bypassed = true` during recording while preserving saved `settings.toml` `[controls]`. | `src/common/input_recorder.cpp`, `src/game/hooks.cpp` |
| M3 | Cheat "applied" flags were cleared on player-pointer changes without undoing guest writes on the previous player or weapons. | Added `RevertAppliedPlayerCheats` and `RevertAppliedBottomlessWeapons` (`IsValidPlayerObject` + `TrackedCheatWeapon` validation) to revert `+0x7C6` Infinite Psi, `+0x7C8` Bottomless Clip, `+0x7C9` Super Psi, and weapon `+0x50` bytes (including dropped weapons) before clearing `g_cheat_applied_*` on player transitions, death, or bypass. | `src/game/hooks.cpp` |
| M4 | `PSIOPS_UPDATE_MOCK_JSON` / `PSIOPS_UPDATE_MOCK_ARCHIVE` were unconditionally active in release builds. | Required explicit `PSIOPS_ALLOW_UPDATE_MOCK=1` (`IsUpdateMockEnabled()`) before honoring `PSIOPS_UPDATE_MOCK_*`, and hard-blocked `ApplyStagedUpdateAndRelaunch()` whenever `g_staged_is_mock \|\| g_snapshot_is_mock` is true so mock mode can never write or spawn `update_apply.{cmd,sh}`. | `src/common/update_checker.cpp` |
| M5 | Linux first-launch compile used `setpgid(0, 0)` without parent-death cleanup, leaving orphaned `clang`/`xbe_recomp` jobs if the parent died. | Captured `parent_pid = ::getpid()` before `fork()`, called `prctl(PR_SET_PDEATHSIG, SIGTERM)` after `setpgid(0, 0)`, and guarded the fork-to-prctl window with `if (::getppid() != parent_pid) _exit(1);` (`GLIBC_2.2.5`). | `XboxXBERecomp/runtime/app/game_code.cpp` |
| M6 | `--headers-only` custom command did not depend on `src/` override sources scanned by `xbe_recomp --headers-only`. | Added `CONFIGURE_DEPENDS` glob over `src/*.{cpp,h,hpp}` and wired `${GAME_SOURCES}` + header scan inputs into `DEPENDS` on both Win32 and POSIX `--headers-only` custom commands. | `XboxXBERecomp/cmake/XbeRecomp.cmake` |
| M7 | `FastMemHash64` lacked inter-round bit rotation, allowing paired MSB flips within a lane to cancel. | Added `Rotl64` and upgraded `FastMemHash64` in both D3D12 and Vulkan with 31-bit rotated 4-lane rounds, rotated lane merge, and rotated 8-byte/1-byte tails + `Mix64`. | `XboxXBERecomp/runtime/gpu/d3d12.cpp`, `XboxXBERecomp/runtime/gpu/vulkan.cpp` |
| M8 | `tools/audit_release.py` silently skipped PE checks when `pefile` could not be imported. | Gate 2b (`.exe`/`.dll` PE checks) and Gate 4 (Win64 zip / CI unpacked checks) now fail hard if `pefile` is missing, while `--platform linux` scopes default Gate 2b discovery to Linux ELF build dirs so Ubuntu 22.04 CI runs without `pefile`. | `tools/audit_release.py` |
| M9 | Kernel `SetEvent` single-waiter direct-grant wakeup checked `!o.notification` without checking `o.type == ObjType::Event`. | Restricted direct-grant wakeup strictly to `SynchronizationEvent` (`o.type == ObjType::Event && !o.notification`). | `XboxXBERecomp/runtime/kernel/objects.cpp` |
| M10 | `HasVisibleUi()` polled `F2` and consumed pending save requests on every call, and D3D12 called it twice per frame. | `D3D12Backend::DrawFrame` now queries `HasVisibleUi()` once per frame for both post-upscale RTV restore and `RenderUi()`, and `settings_ui::HasVisibleUi()` separates `250 us`-debounced `PollOverlayFrameSideEffects` from pure `IsAnyUiElementVisible()`. | `XboxXBERecomp/runtime/gpu/d3d12.cpp`, `src/common/settings_ui.cpp` |
| L1 | Embedded Python HTTP fallback had `'X-GitHub-Api-Version: 2022-11-28',` inside a dict literal (syntax error). | Fixed dict key/value split to `'X-GitHub-Api-Version': '2022-11-28',` in `kPyScript`. | `src/common/update_checker.cpp` |
| L2 | Linux post-`fork()` `CloseExtraFdsInChild` replaced large `_SC_OPEN_MAX` with `1024`, leaking FDs `>= 1024`. | Replaced with async-signal-safe 3-tier cleanup: `SYS_close_range` -> `SYS_getdents64` (`/proc/self/fd`) -> `sysconf(_SC_OPEN_MAX)` bounded up to `65536`. | `src/common/update_checker.cpp` |
| L3 | `ResolveOrig()` called `dlerror()` twice, logging null on the second call. | Cleared stale `dlerror()` before `dlsym`, captured `const char* err = dlerror();` once on failure, and used `dll.c_str()` on POSIX. | `XboxXBERecomp/runtime/cpu/dispatch.cpp` |
| L4 | Vulkan allocated from `extra_desc_pools.back()` forever after one descriptor pool overflow. | Added `extra_desc_pool_idx` per `Frame` (reset to `0` alongside resetting `extra_desc_pools` in `ResetFrame()` and `Submit(true)`), starting each frame on primary `f.desc_pool` and reusing existing extra pools before allocating new ones. | `XboxXBERecomp/runtime/gpu/vulkan.cpp` |
| L5 | Vulkan left `ts_started_` set on the `vkAcquireNextImageKHR` failure/timeout early return. | Cleared `ts_started_ = false` and `frames_[slot].ts_valid = false` on the acquire-failure early return and before `Begin()` in `Submit(true)`. | `XboxXBERecomp/runtime/gpu/vulkan.cpp` |
| L6 | Vulkan `Upload()` called `Submit(true)` mid-draw on upload-ring overflow, breaking active render passes. | Removed mid-draw `Submit(true)` so overflows allocate deferred `HOST_VISIBLE \| HOST_COHERENT` buffers retired via `f.garbage`, fixed `CreateBuffer` map-failure cleanup, and removed dead `upload_reserve_`. | `XboxXBERecomp/runtime/gpu/vulkan.cpp` |
| L7 | D3D12 `upload_reserve_` was assigned in multiple places and never read. | Removed dead `kDefaultUploadReserve`, `upload_reserve_`, and its write-only assignments. | `XboxXBERecomp/runtime/gpu/d3d12.cpp` |
| L8 | Linux shutdown destroyed `SDL_Window` before `kernel::Shutdown(0)` stopped guest and render threads. | Released relative mouse / grab / cursor clip and executed `input::Shutdown()`, `d3d::FlushCaches()`, `perf::Shutdown()`, `logx::Flush()`, and `kernel::Shutdown(0)` before `SDL_DestroyWindow(app::g_window)`. | `XboxXBERecomp/runtime/app/main_linux.cpp` |
| L9 | Two host-path `.string()` calls remained in `DrawToolsDiagnosticsPanel`. | Replaced `app::ExeDir().string()` and `out_lnk.string()` with `app::PathToUtf8(...)`. | `src/common/ui_common.cpp` |
| §7 | `Hook_AdxLock` / `Hook_AdxUnlock` / `Hook_AdxMwidleBorderWait` comments omitted guest calling convention and stack cleanup. | Documented `__cdecl`, 0 stack args, `ret` cleanup, and mid-loop register invariants on `Hook_AdxLock`, `Hook_AdxUnlock`, `Hook_AdxMwidleBorderWait`, and `Hook_AdxSpinYield`. | `src/game/hooks.cpp` |

Dual-platform runtime verification completed across Windows x64 (D3D12) and Ubuntu 22.04 Linux (Vulkan 1.2, `GLIBC <= 2.35`) prior to `v1.2.4` release (`18049d8`):

- **Builds, `M6` codegen dependency proof & SDK parity:** `headers-only-win`, `release`, `debug`, `headers-only-linux`, and `linux-release` (`GLIBC <= 2.35`, freestanding `libPsiOps.so` `NEEDED = []`) all built cleanly (`exit 0`); touching `src/game/hooks.cpp` automatically triggered `xbe_recomp --headers-only` regeneration on both Win64 and Linux (`M6`); `XboxXBERecomp` matched pure-LF `patches/xboxxberecomp.patch` (`1,257,327` B, `0` CR bytes) byte-for-byte.
- **Targeted `H3` / `M2` / `M4` / `M8` / `L1` proofs (`5/5 PASS` Win64 + `5/5 PASS` Linux):** Live windowed resize under D3D12 DLSS 4 Preset K and Linux X11 Vulkan FSR 1.0 recreated render targets and reset/prewarmed upscalers (`H3`); `--record-input` bypassed M&K hooks on `100%` of frames while preserving saved `settings.toml` `[controls]` (`M2`); `PSIOPS_UPDATE_MOCK_JSON` was ignored without `PSIOPS_ALLOW_UPDATE_MOCK=1` and `ApplyStagedUpdateAndRelaunch()` hard-blocked mock execution (`M4`); missing `pefile` hard-failed PE hygiene checks while passing ELF-only Linux checks (`M8`); embedded Python HTTP fallback snippets compiled and parsed cleanly (`L1`).
- **Full regression suites & 7-gate release audit (`100% PASS` on Win64 & Linux):** `tools/test_real_upscalers.py` (`15/15` Win64 + `10/10` Linux), `tools/test_shader_precompile.py` (`2/2` Win64 + `2/2` Linux, `0` mid-game compiles/PSOs), `tools/test_m4_perf.py --mode post`, `tools/test_m2_gameplay.py`, `tools/test_m3_mkb.py`, `tools/test_m3_replay.py` (`8/8` Win64 + `2/2` Linux `.rec` replays PASS), `tools/test_m5_ux.py --skip-unpacked-compile` (`4/4` Win64 + `4/4` Linux), `tools/test_issue2_unicode_and_options.py` (`3/3` Win64 + `3/3` Linux), and all `7/7` `tools/audit_release.py` gates.

## 4. Still open — verified findings

**Zero (`0`) verified High, Medium, or Low findings from §4 remain open on `main`:**

- `H1`, `H2`, `H4`, and `H5` were resolved and shipped in `v1.2.3` (`6d864f6`, see §3a).
- `H3` (both D3D12 and Vulkan), `M1`–`M10`, `L1`–`L9`, and the §7 CRI ADX hook calling-convention comments were resolved in `18049d8` and shipped in `v1.2.4` (see §3b).
- Only the unverified reviewer sub-agent leads in §5 remain as optional future audit candidates.

## 5. Reported by reviewers — not verified

The `v1.2.2` diff did not touch the cited code for any of these (only path-encoding lines changed in the same files), so they are neither confirmed nor resolved.

- **Caches:** shader/PSO metadata caches are not keyed on the shader generator, so a self-update can keep using old shaders (both backends, `shader_precompile.cpp`).
- **Replay:** one replay cursor is shared across ports; replay applies one frame late; the `.rec` is only written on clean shutdown, so a crash loses the recording (`input_recorder.cpp`).
- **Updater:** the Windows apply script breaks on non-ASCII or `%` in the install path; no rollback after a partial copy; Linux redirects are not host-pinned; `wget` exit 8 is mapped to 404; hard 120 s download limit.
- **Upscalers:** jitter stays enabled when a temporal backend falls back to FSR 1.0; FSR3/XeSS init is retried every frame after a failure; descriptor ring of 4 sets; `plugins/` DLLs are not Authenticode-verified at load and the signer check is a substring match; PE bounds arithmetic can wrap in `upscaler_common.cpp`; `xess_abi.h` may be missing a `reserved0` field.
- **Kernel / XDK:** completion packets posted for I/O that failed synchronously (`files.cpp`); unprivileged Linux threads left at a raised nice value (`threads.cpp`); vblank event reset after 250 µs (`d3d8.cpp`); fork-then-allocate in Linux `Relaunch`; DSound notifications can fire twice.
- **Vulkan / D3D12:** custom border colour and precise occlusion features used without querying support; R32F compare sampling; swapchain barrier source stage; `CopyByRegion` scale mismatch; slab heaps never released.
- **Input / UI:** NaN sensitivity survives `std::clamp`; click-to-focus fires the weapon; launcher init failure is treated as "Exit"; file-browser quick-jump list rebuilt every frame; settings saved on every frame of a slider drag; pending guest-settings sync can be overwritten; `g_applying_host_guest_settings` is not RAII-guarded.
- **Tests / tooling:** stale artifacts counted as fresh; tests kill `PsiOps` by image name; settings round-trip check in `test_m3_mkb.py` is vacuous; `test_disc_64bit.py` does not exercise the runtime; `fetch_upscalers.py` moves DLLs into `plugins/` before verifying them; patch-parity check is skipped when the SDK is not checked out; GLIBC check in CI passes on empty output; release scripts do not check for a dirty tree; archives are not byte-reproducible; `psiops.res` is not a link dependency.

## 6. Areas the reviewers reported clean

Guest pointer bounds and `GuestCallFrame` usage in the hooks; the hand-written SHA-256 and JSON parser; Linux shell quoting in the updater; the disc cache including 64-bit offsets; kernel memory commit tracking; IOCP lock ordering; the NGX and FidelityFX ABI headers; the CMake path-remapping block; `extract_xbe.py`; version strings (consistent at `1.2.2`).

## 7. Notes on code new in `v1.2.2`

Skimmed, not reviewed in depth:

- `Hook_AdxLock` / `Hook_AdxUnlock` / `Hook_AdxMwidleBorderWait` validate the guest addresses they write. (Calling-convention and stack-cleanup comments are now documented on all four CRI ADX hooks in `src/game/hooks.cpp`; see §3b.)
- The ADX mutex hooks replace the guest functions on every platform, not only Linux. (`PROJECT_MEMORY.md` §16/§17 now records that all `8/8` Windows and `8/8` Linux `.rec` deterministic replays passed with these hooks active.)

## 8. Environment observations (main checkout)

- `core.autocrlf` is `true` at system scope and not overridden for the repo or the SDK submodule. Git prints "LF will be replaced by CRLF" warnings for patched SDK files. The exported patch is currently clean (zero CR, matches the live diff), but this is fragile; `git -C XboxXBERecomp config core.autocrlf false` would make it robust. Not changed by this session.
- `AGENTS.md` is untracked in the main checkout, so it does not exist in other worktrees or clones. `CLAUDE.md` refers to it as optional for that reason.
- `tools/audit_release.py` Gate 1 scans **all refs**, so commits on `claude/*` branches are audited too. Commits from this worktree use the same noreply owner identity, and `CLAUDE.md`, this file and the commit trailer were checked against the audit's text scanner (zero hits).

## 9. Status after the launcher redesign branch (`claude/game-launcher-redesign-a25ea8`, 2026-11-28)

That branch rewrote the launcher and overlay UI code (see `handoff.md`). It was not a fix pass for this review, but it changes the status of the UI findings:

| Finding | Status on that branch |
|---|---|
| L9 / §3: two host-path `.string()` calls in `ui_common.cpp` | Closed. The shortcut code moved to `ui_panels_tools.cpp` and uses `app::PathToUtf8`; no `.string()` / `.generic_string()` on a host path is left in `src/common/` or `src/ui_kit/`. |
| §5: file-browser quick-jump list rebuilt every frame | Closed. `FileBrowserUi::RefreshQuickJumps()` runs on open and on navigation only. |
| H1: F1 Controls tab re-locks its own mutex through `app::Save()` | Fixed on the redesign branch as well: `claude/fix-review-high` was merged into it (§3a). `DrawControlsSettingsPanel` releases its lock before `app::Save()`, and the overlay's Controls call passes `auto_save = false`. |
| M10: `HasVisibleUi()` has side effects and is called twice per frame on D3D12 | Closed: `main` (`v1.2.4`, `18049d8`, §3b) was merged into this branch; `D3D12Backend::DrawFrame` queries `HasVisibleUi()` once per frame and `settings_ui::HasVisibleUi()` debounces `PollOverlayFrameSideEffects` separately from `IsAnyUiElementVisible()`. |
| §5: GLIBC ceiling check in Linux CI passed on empty `objdump` output | Closed on the redesign branch (`R10` in `.github/workflows/build.yml`): empty `v` now exits non-zero. |
| §5: stale capture `.bmp` files counted as fresh in UX tests | Closed on the redesign branch (`L8` in `tools/test_m5_ux.py`): target `.bmp`/`.png` files are unlinked before each capture, all 6 launcher tab hashes must be distinct, and `file_browser` must differ from `tab0_play`. |
| §5: launcher init failure is treated as "Exit" | Still open; `RunLauncher` returns `false` when the host cannot start, as before. |

### 9a. Pre-merge review & hardening pass on `claude/game-launcher-redesign-a25ea8` (2026-11-29)

Before merging `claude/game-launcher-redesign-a25ea8` into `main`, an adversarial review of the launcher kit (`src/ui_kit/`), launcher/overlay host adapters (`src/common/`), CI workflow, packaging, and test scripts identified and resolved 19 items (`R1`–`R10` and `L1`–`L9`, plus `M4` mock-update opt-in parity):

| ID | Summary of fix | Files |
|---|---|---|
| R1 | Checked `HRESULT` on `ResizeBuffers` and every `GetBuffer` in `Host::ResizeSwapchain`; logged `GetDeviceRemovedReason()`, exited modal size-move, and guarded `RenderFrame`/`CaptureBackbuffer` on device loss or null backbuffers. | `src/ui_kit/kit_host_win32_d3d12.cpp` |
| R2 | Used `WS_OVERLAPPED \| WS_CAPTION \| WS_SYSMENU \| WS_MINIMIZEBOX` (`+ WS_THICKFRAME \| WS_MAXIMIZEBOX`) for `custom_frame` windows and handled `wp == FALSE`/`TRUE` in `WM_NCCALCSIZE` so `SW_MAXIMIZE` clamps natively to `rcWork` on any monitor/taskbar edge. | `src/ui_kit/kit_host_win32_d3d12.cpp` |
| R3 | Exposed lock-free `mkb::ConsumePendingHostSaveRequest()` and consumed it in `settings_ui` (`PollOverlayFrameSideEffects` & `Draw`) so async in-game rebinds save once to `settings.toml` even if the `F1` overlay closes or switches tabs immediately. | `src/common/mkb_input.{h,cpp}`, `src/common/settings_ui.cpp` |
| R4 | Cleared ImGui gamepad nav keys and `io.ClearInputKeys()` in `SyncImGuiMouseFlags(false)` and cancelled active rebind / nav state when `Draw()` closes the overlay via `Close` button. | `src/common/mkb_input.cpp`, `src/common/settings_ui.cpp` |
| R5 | Withheld `GamepadFaceLeft` (`X`), `GamepadFaceUp` (`Y`), `GamepadL1`, and `GamepadR1` from `io.AddKeyEvent` in `PollGamepadNavToImGui` so holding `X` in `F1`/`F2` never triggers Dear ImGui's internal `##Windowing` switcher. | `src/common/ui_common.cpp` |
| R6 | Disabled shell `Play`/action/banner/`Exit`/`Save` chips when `input.modal_blocking` is true, disabled non-table Controls cards and In-Game Controls options while rebinding, and clipped `PollImGuiRebindInput` `LMB` capture to the Controls content rect so window chrome (`Close X`) remains clickable without binding `LMB`. | `src/ui_kit/kit_shell.cpp`, `src/common/mkb_input.cpp`, `src/common/ui_panels_options.cpp` |
| R7 | Restored focus cleanly (`state.status_up_unmoved = true`) when activating a focused status-bar `Save settings` chip clears `is_dirty()` and hides the chip. | `src/ui_kit/kit_shell.cpp` |
| R8 | Enforced zero **gameplay-phase** resource/lock stalls (`wait_res_ms == 0.0` across `gameplay_active` rows in `perf.frames.csv` and `top_spikes_gameplay`, while preserving `stalls.lock_stalls` presence checks and allowing GPU-safe `MmFreeContiguousMemory` fence sync during level-teardown transitions), warm `compile_count == 0` & `pso_create_count == 0`, `m_gp.frames > 0`, and non-empty `state_log.jsonl` `gameplay_active` records in `verify_60_vs_30_fidelity` (covered by `_self_test_m4_logic`). | `tools/test_m4_perf.py` |
| R9 | Required `shaders.pso_create_count` in `perf.json` (`== 0` on warm runs) and promoted missing `'session shader summary'` and warm `not aot_cached_skip` from warnings to errors. | `tools/test_shader_precompile.py` |
| R10 | Included Gate 3 (`source.zip` HEAD parity) in `audit_release.py --ci --require-archives --platform win64`; hardened CI with non-empty GLIBC verification, `gen_ui_kit_fonts.py --scan-binary` on both Linux and Win64 binaries, headless lavapipe 6-tab `test_m5_ux.py --only-launcher-tabs` on Linux CI, and `--require-archives` on Linux `audit_release.py`. | `.github/workflows/build.yml`, `tools/audit_release.py` |
| L1–L5 | Gated launcher placement tracking off under `--launcher-scale` / `--launcher-maximized` (`L1`); refreshed placement baseline on `SaveSettings` and checked `window_placement_changed` in `ApplyStagedUpdate` (`L2`); added `ui_kit::ResetWidgets()` before `ImGui::DestroyContext` in both hosts (`L3`); queried live primary-monitor DPI via `GetDpiForMonitor` in `ChooseWindowSize` (`L4`); guarded `U+2014` with `FindGlyphNoFallback` in `kit_shell.cpp` & `settings_ui.cpp` (`L5`); gated `HasMockUpdateEnv()` on `PSIOPS_ALLOW_UPDATE_MOCK=1` in `launcher_pages.cpp` & `settings_ui.cpp`; switched the in-game `F1`/`F2` overlay to `RenderTier::Software` on software GPU adapters (`llvmpipe`/`lavapipe`/`WARP`) so CPU rasterizers skip multi-pass shadow/glass work. | `src/ui_kit/kit_{host_win32_d3d12,host_sdl_renderer,widgets,shell}.*`, `src/common/{launcher_ui,launcher_pages,settings_ui}.cpp` |
| L6–L9 | Added `inter`, `open font license`, and `phosphor` to Gate 2 `THIRD_PARTY_NOTICES.md` checks (`L6`); extended `gen_ui_kit_fonts.py --scan-binary` with `audit.scan_binary_paths` and widened `worktree_or_agent_dir` in `audit_release.py` (`L7`); unlinked stale `.bmp`/`.png` captures, required 6/6 distinct tab hashes + `file_browser != tab0_play` in `test_m5_ux.py`, and failed on empty `dlss_preset_actual` when a non-`auto` DLSS preset is requested in `test_real_upscalers.py` (`L8`); added explicit Win32 `sdl3_SOURCE_DIR/include` in `CMakeLists.txt` and documented `XBE_LAUNCHER_NATIVE_FRAME=1`, `dp` `--launcher-size` units, and `--launcher --capture-launcher-sequence` (`L9`). | `CMakeLists.txt`, `tools/{audit_release,gen_ui_kit_fonts,test_m5_ux,test_real_upscalers}.py`, `README.md`, `docs/LAUNCHER_KIT_SPEC.md` |

Line numbers in §1–§8 refer to `ff3b1d2`; `ui_common.cpp`, `launcher_ui.cpp` and `settings_ui.cpp` are substantially different on the redesign branch.
