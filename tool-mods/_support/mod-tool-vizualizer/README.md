# Windhawk-Mod-Lab Tool: Mod Vizualizer

A tool for **mod authors and anyone chasing a "works after I toggle it"
problem**. It writes plain text files that show how your Windhawk mods really
exist on this machine, and what happened to them after a restart. It changes
nothing: no mod is enabled, disabled, reordered or reloaded.

## Why

Windhawk's own list says which mods are enabled. It does not say which are
actually loaded into Explorer right now, in what order they arrived, or which
of them reach for the same taskbar element. After a restart some mods come up
"close but wrong" until they are toggled off and on, which looks like a race
between mods that share the same XAML tree. This tool records the facts that
decide that: who loaded, in which order, and how many seconds apart.

## What it writes

Three kinds of fact, into the output folder:

- **Report** (`mod-report_<time>[_label].txt`): every installed mod with its
  version, enabled state, target processes and when its settings last changed;
  then, for each running target process, the mods loaded into it **in load
  order**; then findings; then the taskbar parts that more than one mod touches.
- **Timeline** (`mod-timeline_<time>.log`): one line per event, with seconds
  since the tool started. A mod DLL appearing in or leaving a process, and
  processes starting and exiting, are all logged. If the tool is running when
  you restart, the timeline is the boot sequence of your mods.
- Reports are written once when the tool starts, once when the watch window
  ends, and again whenever you change any setting. Type a word into **Label**
  to take a report on demand; it is added to the file name.

## Findings it reports

- Enabled mod that is not loaded in a target process that is running.
- Mod DLL loaded in a process although the mod is disabled.
- Loaded DLL that is not the build the registry currently points to (a stale
  build left in the process).
- Target processes it could not read (for example elevated ones).

## Shared taskbar parts (heuristic)

It scans each installed mod's source for the names of well-known taskbar
elements and system modules (`SystemTrayFrameGrid`, `taskbar.dll`, ...) and
lists the ones that more than one enabled mod mentions. This is a search for
**candidates for conflict**, not proof: a mod that names an element may only
read it. Treat it as where to look first.

## Timing

While running it checks the target processes once a second for the **Watch
window** (default 180 seconds), then every five seconds. It only enumerates
loaded modules. Disable it when you are done.

## Privacy

Reports contain mod ids, versions, process names and ids, and times. They do
not contain mod settings, window titles, user names or file paths.

## Settings

| Setting | Default | Meaning |
|---|---|---|
| Output folder | `%USERPROFILE%\Documents\Windhawk Mod Reports` | Environment variables are expanded; missing folders are created |
| Label | empty | Added to the next report's file name; changing any setting writes a report |
| Watch window (seconds) | 180 | How long to poll every second after the tool starts |
| Scan mod sources | on | Look for shared taskbar parts in installed mod sources |

## Status

Version 0.1 is the first population of the idea: facts only. Reordering mods or
changing what loads is deliberately not attempted.
