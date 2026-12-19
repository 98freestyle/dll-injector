# Changelog

## 1.2.0

- Redesigned interface: cards, rounded controls, a midnight green accent, icon buttons with tooltips, a switch for waiting, and a status line that shows success and errors at a glance.
- Simpler profiles: type a name in the profile box and save. Saving under an existing name updates that profile.
- Dark drop-down lists, and Enter starts the injection.
- The version is shown in the window.
- Release notes include the SHA-256 hash and requirements.

## 1.1.0

- One executable for 32-bit and 64-bit targets. `dll-injector.exe` now loads 32-bit DLLs into 32-bit processes as well as 64-bit DLLs into 64-bit processes, and explains a mismatch.
- The process list shows each process ID, so one of several processes with the same name can be picked.
- Command line: `--pid`, `--no-wait`, `--timeout` and `--delay` options. Invalid arguments exit with code 2.
- Error messages give the actual cause, and suggest running as administrator when the target is elevated.
- Sharp text on every monitor (per-monitor DPI) and support for long paths.
- A damaged profiles file no longer stops the app from opening.
- Releases ship one `SHA256SUMS.txt` and take their notes from this changelog.

## 1.0.1

- Ship one standalone `dll-injector.exe`: desktop UI without arguments, CLI with arguments.
- Publish the executable directly as a release download, with a SHA-256 checksum.
- Preserve terminal output and redirected CLI output; add `--help`.

## 1.0.0

- Native Win32 desktop interface with dark surfaces and keyboard navigation.
- Running process selection, DLL file picker and drag-and-drop.
- Saved Unicode profiles with remembered selection in roaming AppData.
- Shared injection engine and preserved waiting CLI.
- x64 validation, normal-user manifest, version resources and release packaging.
