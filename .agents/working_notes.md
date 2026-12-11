# Working Notes - Windhawk Mod Lab

## Dec 11 - Lab issues #5 / #1 / #4 (VD Switcher UNTESTED candidate)

Machine is 26300.10251 (reporter of #5 was on 10248).
- #5 (experimental positions, "Taskbar RootGrid not found"): UNTESTED candidate
  in taskbar-vd-switcher.wh.cpp. `FindTaskbarRootGrid` now finds TaskbarFrame
  and RootGrid by NAME with depth tolerance, and on failure logs the top six
  levels of the tree (`[Inject] tree:` lines). If it still fails live, those
  log lines say what Windows changed. COMPILE_OK only.
- #1 (activeTextColor lost on hover): UNTESTED candidate. Label TextBlock now
  gets a local Foreground (active or inactive brush), so hover/pressed visual
  states cannot swap it. Cause not confirmed live.
- #4 (Folder Menus SystemTrayFrameGrid, 25H2): already fixed in published 2.1
  (FindLiveSystemTrayFrameGrid present upstream). No code work; reply to the
  reporter only when the user approves.
- Next: user live-tests VD Switcher on this build (both fixes), then decides
  version bump / PR. No `@version` change made.

## Oct 29 - Windows 26300.9818 fallout (user is SITTING ON these)

User decision: wait out the taskbar-size trouble (a past Windows update broke
the same area and a later one fixed it). None of the items below is being worked.

- Windows: this machine is 26300.9818 (26H2); KB5127936 + KB5132402 landed Oct 29.
  Upstream issue #6294 (build 26300.9807, closed): Microsoft did not publish
  symbols (`windows.storage.dll`, `uDWM.pdb` HTTP 404), so mods that need them
  fail to hook; #6320, #6347, #6390, #6564 closed as duplicates. No workaround,
  no maintainer fix as of Oct 24. Unverified whether 9818 fixed it - check the
  Windhawk log for symbol-download failures before blaming our code.
- Native multi-row taskbar leaves the whole system tray squished in the lower
  half. Out of scope. Only lead: a taskbar-height mod conflict (styling-guide
  #706); test by disabling "Taskbar Height and Icon Size".
- Restart "settling": OmniButton Customizer, Tray Utility Customizer, Taskbar
  Labels (and others) need an off/on toggle after a restart. Live evidence from
  Explorer's module list: load order was notification-icon-spacing, privacy,
  folder-menus, labels, taskbar-styler, vd-switcher, icon-size, omnibutton,
  tray-utility - OmniButton and Tray Utility were the LAST two loaded.
  Hypothesis only. The visualiser below exists to prove or kill it.
- Privacy camera indicator stuck lit after a video call ended (hardware switch
  feature): only re-enabling the experimental toggle clears it. UNVERIFIED
  hypothesis: `CameraPrivacyMonitor` holds a `SharedReadOnly` MediaCapture whose
  `StateChanged` stream dies or goes stale while another app owns the camera;
  the fallback liveness read is five minutes. Candidate fix: re-initialise on
  camera device-watcher events and shorten the liveness read while a capture
  app is active. Not looked at in code yet.
- Task Manager Tail shown "Loaded x3, Unloaded x1" in Windhawk's loaded-mods
  window is BY DESIGN (tool-mod template, `@include windhawk.exe`): service
  process declines (Unloaded), tray process and the Windhawk UI process load as
  launchers, and one `-tool-mod` child does the work (mutex keeps it single).
  Not a bug. Installed copy is the published 1.1; the lab copy additionally
  terminates its child on unload.
- Windhawk has no global log. Per-mod `Wh_Log` shows in the mod's editor log
  panel; DebugView with Capture Global Win32 started BEFORE a restart is the
  way to see a boot. `UIData/user-data/logs` is the app's own log, not mods'.

## NEW - Mod Vizualizer (tool-mods/mod-tool-vizualizer.wh.cpp), v0.1 candidate

Grew out of the Oct 16 "mod visualiser and load-order organizer" idea. Tool mod
(runs in the `windhawk.exe` tool process, same scaffold as Task Manager Tail).
READ-ONLY by design: it observes, it does not reorder anything yet.
- Data sources (all verified on this machine): registry
  `HKLM\SOFTWARE\Windhawk\Engine\Mods\<id>` (Disabled, Include, Exclude,
  Version, LibraryFileName, SettingsChangeTime); each target process's module
  list via `EnumProcessModulesEx` (this IS load order - `Process.Modules`
  matched it); `ModsSource\<id>.wh.cpp` scanned for shared taskbar element and
  system-module names (heuristic conflict candidates).
- Output to `%USERPROFILE%\Documents\Windhawk Mod Reports`: a report (installed
  mods, per-process load order, findings, shared parts) at start, at end of the
  watch window, and on any settings change; plus a timeline log of every mod DLL
  appearing/leaving with seconds since tool start - so it must be RUNNING when
  Windows restarts to catch the boot race.
- Status: COMPILE_OK (lab gate). NOT live-tested. Full submission preflight not
  run: this machine has no Python 3.12. `check-tool.ps1` also fails because
  `assemble.py` rejects an empty `components.list`; v0.1 uses no shared
  components (left as is; fix the script or add a component later).
- IDENTITY: `@id` `mod-tool-vizualizer` is the user's (from the filename they
  gave). `@name` "Windhawk-Mod-Lab Tool: Mod Vizualizer" is PROVISIONAL (my
  placeholder following the `mod-tool-` convention and the user's spelling) -
  user to confirm or replace. See mod-identity.md.
- Next: user live-tests it across a restart; read the timeline for who loads
  when and which toggled mods load last. Later ideas, none started: a report
  diff between two restarts, hook-symbol overlap (not just element names), and
  only then anything that influences load order (Windhawk has no supported
  ordering API - research before promising it).

## Current - October 9: local candidates and experiments

All seven user-facing mods are published. No publication work is pending here.
Landing-page follow-up: add a clean Task Manager Tail screenshot when available;
the clock spacer currently uses its existing multi-row working example.
Current user priority: Recall / OneDrive additions to Privacy Indicator Anchor,
then independent experiments under `experiments/`. No pushes before fresh human
live approval. Existing mod identities and version headers stay unchanged.

- Privacy: UNTESTED candidate adds Content.Recall / Content.OneDrive (off by
  default) and recall / onedrive layout tokens. Current evidence is named-process
  presence in Explorer's session and disabling policy; never claim confirmed
  capture/sync. Native icons remain. Next: user runs
  outputs/live-test-privacy-recall-onedrive-2026-10-09.md. Full native-state
  detection remains research, not a completed capability.
- Confirmation lights: checker + Windows tray/panel host; selectable colors,
  green good / yellow checking or working / red failed or stale / gray unknown.
  GUARD uses read-only DCG diagnostics and optional TOML/version expectations;
  BACKUP/LINK are user-supplied reports, unknown until configured. Next: live
  UI test and user's chosen real reports. No repairs or exceptions granted.
- Icon hosting: target is inside OmniButton or Quick Settings' gutter.
  Current executable experiment is an anchor probe and external overlay,
  not native injection, layout-space reservation, or a powerCircle token.
  Next: verify native host identities and test the overlay; then native lease.
- Stats dashboard: local HTML visual prototype, simulated data; square and
  rectangular widgets, three palettes, saved layout, size/style/order controls.
  Next: user's visual review. Browser policy blocked local-file preview here.
- Power Circle packaging/publishing: user's separate workstream. Lenovo remains
  read-only Fn+Q reporting; desktop adapters may also launch GPU tasks.

- NEW TOOL CONCEPT (Oct 16, user idea; v0.1 candidate started Oct 29 - see the
  Mod Vizualizer section above): working name
  windhawk-mod-visualiser-and-order-organizer. One in-mod tool that helps
  developers and users SEE how their installed mods exist and interact (or
  conflict), and ultimately lets them control load order (or similar) so
  conflicts resolve. Motivating local observation: after a restart, OmniButton
  Customizer, Tray Utility Customizer and "Taskbar Labels for Windows 11" must
  each be toggled off then on before they obey their specific settings. All
  three come up CLOSE but miss some detail until reloaded - suggests a
  load-order/timing race over shared taskbar XAML. NOT being resolved now;
  capture symptoms (which detail is missing, per mod) when it next happens.

Parked: privacy filler, chevron sharing, always-show utilities, Omni animation,
and cross-mod placement coordination. Tree Dump remains paused by the user.
Grid lines remain an unscheduled concept. Discussion concepts remain independent.

Earlier checkpoints preserved in knowledge/lab-handoff-before-experiments-2026-10-09.md.
