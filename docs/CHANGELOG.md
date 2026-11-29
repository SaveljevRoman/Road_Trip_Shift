# Changelog

[Русская версия](CHANGELOG_RU.md) · [Implementation plan](IMPLEMENTATION_PLAN.md) · [SCS SDK references](SDK_REFERENCES.md)

## 0.3.3 experimental — 2026-11-29

- Show selected transmission-mode notices on any vehicle with the mode indicator enabled.

- Add configurable Ctrl+F10 gearbox bypass and Ctrl+F11 live INI reload with localized native HUD feedback. File reads and writes during driving run in background workers. The log queue is bounded, and the HUD skips pointer lookups when idle. Native rendering and frame latency await an ATS drive.

- `anti_hunt` no longer learns a lower ceiling from an upshift that its existing ceiling already limited. The F-150 9→8→7→6 and Bronco 8→7 regressions pass in the native harness. The build passes the Windows logic, logging and native suites and validation against the installed ATS image. Driving validation is pending. The separate abrupt shifts during temporary Normal recovery remain under investigation.

## 0.3.2 experimental — test build, 2026-11-05

Base: `main` at `93e3c34`. Selected changes were transferred from PR #1 (`d3c4087` and its uncommitted HUD/diagnostic work) into `fix/selected-features-from-main` in the primary checkout. The DLL identifies as **0.3.2 experimental**: one test build combining the review fixes and the debug_01 fixes below. If driving validation passes, it goes to `main` through a pull request; it is not a public release yet. Package: `build.ps1 -GameExe ... -Publish` passed all tests, the 20-site check and public-file checks; DLL SHA-256 `12CDA5D940FBF79B44EEC96B87A3BC791CB73399EDE23BCB1DD1B3D9976A5707`, installed with `Install.ps1`. Hashes of 0.3.1 builds below are historical. Not driven yet.

### Added and changed

- Add versioned `debug/debug_XX.md` diagnostic handoffs, a README pointing to the latest report, and a full first report for the post-review Bronco drive. Publish curated findings for cross-machine/agent continuation, keep raw logs private, and provide a matching chat export. AGENTS/CLAUDE, project memory and navigation document this workflow; no runtime code changes accompany it.

- Discover the keyboard accelerator binding from the active profile's `controls.sii`, including supported remappings, local/Steam profiles, redirected Documents and `-homedir`; no hardcoded W fallback.
- Preserve the main double-tap/hold/release detector, analog pedal/trigger kickdown and pause/brake cancellation policy. Per-press SDK confirmation and the extra PR release-required latch are excluded; SDK confirmation remains deferred.
- Economy cruise temporarily uses the current plugin Normal path to recover speed. Recovery starts beyond a **3 km/h deficit**, stays active inside the band and returns to Economy at the target. ACC braking and driver input cancel recovery; re-entry uses the same band. Temporary High Power has priority and does not overwrite the saved setting.
- Preserve the main `anti_hunt` foundation, add native-downshift/increased-demand evidence and account for the current gear so a ceiling does not itself create or deepen a downshift.
- Fix hook reinitialization bookkeeping and reject reinstallation over unrestored patches. Free unpublished executable blocks on preparation failures; retain published blocks until process exit with separate accounting.
- Add a keyed native ATS HUD notice for selected transmission-mode changes: EN/RU, mode colors, approximately 2.5 seconds, rapid-change coalescing. Correct the Win64 native-call argument layout exposed by the offline HUD harness.
- Extend event/CSV/status diagnostics with input gates, configured/temporary mode provenance, native gear candidates, plugin returns and observed gears. Add engine/electrical/brake/retarder/clutch/wear availability, process memory/handles, hook-memory counters and sampled QPC timings. Cruise transitions record precise error, interval and entry band.
- Retain automatic discovery of 20 hook sites without a version/hash whitelist, stock engine/shift maps, bounded 50 MiB logs and optional diagnostic disable.
- Expand logic/native tests, HUD ABI/signature checks and GitHub Actions compilation/offline tests. Update EN/RU installation and driving checklists.
- Add the canonical implementation plan and persistent project decisions. Archive the old dirty worktree and local recovery material outside the repository before removing obsolete local build/prototype/research copies; retain the compiler and IDE settings.
- Add root `prompt.md` with a self-contained Claude review handoff, selected behavior, known unfixed issues, source entry points and verification commands.

### Review fixes

- **Keyboard binding no longer depends on a 256 KiB log tail.** `ProfileLog` follows `game.log.txt` incrementally: it reads only appended bytes, keeps the newest profile path of the whole current log and clears it only for a new or truncated log (smaller size or different first 64 bytes). The once-per-second 256 KiB reread on the game thread is gone. Tests cover a 1 MiB log whose old tail loses the profile, paths split between reads, a real profile switch and a restarted log; the native fixture grows the log past 256 KiB.
- **Why the binding was lost after about five minutes:** every plugin event (PERF, GEAR_CHOICE, MEMORY, ENGINE_STATE, INPUT_GATE and others) was also echoed to the SDK log, which is `game.log.txt`. By estimate that is about 1 KB/s, enough to push the profile line out of a 256 KiB tail in roughly five minutes. Driving diagnostics now stay in the plugin's own logs; only lifecycle/configuration messages reach the game log.
- **`-homedir`:** the game keeps its data in `American Truck Simulator` inside that path (community reports, not checked on the owner's setup). The path was previously used directly, so the game log could not be found there.
- **`anti_hunt` release under ACC:** release required speed within 0.6 m/s of the displayed cruise target. Adaptive cruise behind slower traffic can stay below it without braking, so a learned ceiling could hold indefinitely. Release now needs the 8 s minimum hold plus 3 s of eased load: throttle at most 0.60 while speed does not fall by more than 0.6 m/s. Downhill overspeed without throttle also releases it.
- **`native_load_reversal` noise:** any throttle increase above the trial value counted as extra demand. It must now exceed that value by the guard's existing 0.05 noise floor, already used for pedal and brake. The recorded Bronco chain still learns its ceiling.
- Checks: logic tests pass (macOS clang and MinGW build); the DLL, native and logging tests compile with MinGW GCC 16 and the project's `-Werror` flags. Native and logging tests were **not executed** (no Windows host), and the package and installed-game signature checks were not rebuilt. The trip log was unavailable, so it is not established that the `anti_hunt` changes explain the High Power episode.

### Windows package validation — 2026-11-05

- Built Claude's review changes at `a6998cc` on Windows through `plugin/build.ps1 -GameExe path_to_game/bin/win_x64/amtrucks.exe -Publish`, without changing implementation code.
- Logic, native and log-retention tests passed, including growing-log profile discovery, diagnostic routing, native HUD execution and all 20 gearbox/HUD signature checks against the installed ATS image. DLL, ZIP, build manifest and SHA-256 sums in `release/` were refreshed.
- Installed the same DLL locally with a backup of the previous one; the existing INI was verified unchanged. The version remains 0.3.1 experimental. These changes still need driving validation; no public GitHub release was created.

### Fixes after the debug_01 drive review — 2026-11-05

Source: [debug_01](../debug/debug_01.md) plus a replay of that drive's local event/CSV logs; details in [debug_02](../debug/debug_02.md).

- **Rare `frame_end` stalls: key-binding file reads moved off the game thread.** All 51 `frame_end` calls above 5 ms (max 18.8 ms) matched the 51 in-frame `keyboard_binding` reads above 5 ms (max 18.7 ms): the once-per-second `game.log.txt`/`controls.sii` read ran synchronously inside the frame callback. A `BindingWorker` thread now does these reads; `frame_end` only posts a request and applies the newest finished result, with the same 1 s cadence and reload triggers. Requests during a read coalesce. The worker holds a module reference and refcounted state, so a read still blocked at shutdown cannot touch freed state or unloaded code; the game thread does all logging. If the thread cannot start, the old synchronous read is used. The timing section is renamed `keyboard_binding_io` because it no longer measures in-frame time. `KEYBOARD_BINDING_WORKER START/STOP` lifecycle lines were added.
- **`anti_hunt` learned ceilings without any upshift.** When learning restarted after braking or a cruise resume, the engaged gear became a "trial". Re-acceleration then raised demand while speed was still falling, the stock gearbox downshifted, and `native_load_reversal` learned a ceiling. In the drive this produced the 9:30 ceiling of 9 right after ACC braking, which started the 9:30–10:13 chain, and the 11:36 ceiling of 8 above the current 6th gear after a resume. `native_load_reversal` now requires an upshift observed while learning, and an upshift chain starts at that upshift. Main's heavy-load evidence on the engaged gear is unchanged. `CRUISE_GUARD HOLD` now records `failed_gear`, `trial`, `trial_speed_kmh`, `entry_throttle`, `peak_throttle` and `trial_age_ms`.
- Checks: logic, native (5 repeated runs) and log-retention tests pass on Windows with MinGW GCC 16 and `-Werror`; the DLL builds; all 20 gearbox sites and the HUD signatures validate against the installed ATS 1.62.1.1 image. New tests: a blocked loader cannot stall `refresh_keyboard_binding()`, requests coalesce, `stop()` times out safely and the thread exits later, and the synchronous fallback still works. Guard tests reproduce both drive cases (the previous guard learns 9 and 8; the new one learns nothing), keep main's engaged-gear heavy failure, and test the chain baseline and recorded evidence. A replay of the drive CSV removes exactly those 2 of 8 holds. Instruction sync and the public-file privacy/link checks pass. The `release/` ZIP was not rebuilt (`build.ps1` packaging needs PowerShell 7), so `Check-PublicFiles.ps1` reports its bundled docs as stale until the next `-Publish` build. The DLL was built with the same compiler commands and flags as `build.ps1` (no PowerShell 7 on the test machine), contains no absolute paths, and was installed locally the way `Install.ps1` does it: backup, unchanged INI, hash check. SHA-256 `6D084B4472390216E0DBBDAC11E5CDAAD3DE8C91BD7CDA7066F19A52B3958153`. **Not driven yet.**
- Update, same day: after PowerShell 7 was installed, `build.ps1 -GameExe ... -Publish` refreshed `release/` (DLL, ZIP, manifest, checksums), and `Check-PublicFiles.ps1 -History` passes. The packaged DLL (SHA-256 above) replaced the manually built one through `Install.ps1`; the code is the same, the bytes differ only in build paths. The plan no longer links to `debug/` from the packaged copy.
- The owner approved the next diagnostics design (acceleration/grade, drivetrain ratios, shift episodes, a shift trace recorder, gearbox counters, offline replay; implementation plan item 11). Implementation waits for a separate owner command; raw trace data is deleted after its analysis is written to `debug/`.
- **Still open:** the re-learning at 9:44 and 10:01 remains in replay. Cruise demand drops to about 0–0.04 while speed falls, the stock gearbox upshifts 8→9, then demand returns (peak about 0.6) and the gearbox goes back to 8 within about 1 s. This is an observed upshift followed by a stock downshift, so it meets the guard's rule and suppresses that hunting. A near-zero entry also began the 8:14 chain, where high demand then failed to gain speed in 9th, so entry throttle alone does not mark a false hold. Whether to hold in the lift-off case is the owner's decision (implementation plan, item 10).

### Validation and known issues

- DLL build, logic/native/log-retention tests, installed-game hook/HUD signature checks, package/checksums and public-file checks passed. Those checks do not establish correctness of every driving scenario. The remote CI workflow has not been run for this snapshot.
- The owner confirmed single-pedal Economy and initially successful keyboard kickdown on Bronco. The examined drive shows six successful kickdown activations before keyboard binding discovery fails.
- **Fixed in code, driving check pending: keyboard kickdown could disappear as the game log grew.** Profile discovery reread only the last 256 KiB and cleared the selected path when the profile line left that tail; see Review fixes. No W fallback was added.
- **Open: High Power cruise and `anti_hunt` release.** The examined native chooser requests a higher gear while the plugin returns the learned ceiling. The initial downshift belongs to the game; subsequent ceiling enforcement belongs to the plugin. Learning noise and ACC-independent release were changed (see Review fixes); compare with `anti_hunt=0` on the same road before considering it resolved. No fixed speed-to-gear rules. Do not use the owner's off-road/crash segment as validation.
- No previous sub-km/h Economy/Normal chatter appears in the examined drive: recovery entries exceed 3 km/h; exits follow target arrival or a selected-mode change. This is evidence from one drive, not a universal guarantee.
- The owner reports ACC recovery appears to work; broader confirmation remains pending. Per-press SDK confirmation, other vehicles and untested screen/ABI scenarios are not claimed complete.

### Review starting points

1. `keyboard_binding.h`, `binding_worker.h`, `load_keyboard_binding()` and `refresh_keyboard_binding()` in `road_trip_shift.cpp`: profile discovery and invalidation, growing/truncated logs, stale binding risks, worker lifetime/coalescing and the synchronous fallback.
2. `cruise_guard.h`, `choose_gear()` and the adjacent/direct caller distinction: evidence for a failed upshift, ceiling lifetime, downshift preservation and mode/target changes.
3. `cruise_acceleration.h` and native reader integration: hysteresis, ACC/input cancellation, immediate High Power precedence and restoration.
4. `hook_memory.h`, hook installation/rollback/reinitialization and `native_hud.h`: executable-code lifetime, ABI and live-pointer assumptions.

The [implementation plan](IMPLEMENTATION_PLAN.md) owns current statuses and next checks. This changelog records what changed and what remains unresolved. Raw driving logs and private analysis artifacts are excluded from Git.
