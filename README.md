# DLL Injector

A compact, native Windows desktop utility for loading a DLL into a process you own or are authorised to inspect. Built with C++17 and Win32; no third-party runtime or framework required.

## Features

- Dark desktop interface with process dropdown, refresh and keyboard navigation.
- DLL browsing and single-file drag-and-drop.
- Background injection with clear status and Windows error messages.
- Optional process waiting, with cancellation and a 10-second startup grace period.
- Add, rename/edit, delete and select profiles; the last selection is restored.
- Unicode paths and profiles stored in `%APPDATA%\DllInjector\profiles.txt` as UTF-8.
- Original command-line interface backed by the same injection engine.
- x64 and x86 builds, DLL and target architecture validation, normal-user execution, application icon and version metadata.

## Screenshot

> Screenshot placeholder: add `docs/screenshot.png` showing the desktop interface with a sample process and DLL. Do not include private paths or unrelated process names.

## Download

Download from [Releases](https://github.com/98freestyle/dll-injector/releases): `dll-injector.exe` for 64-bit targets, `dll-injector-x86.exe` for 32-bit targets (e.g. older games). The DLL must match the target: x64 DLL for 64-bit, x86 DLL for 32-bit. Run it without arguments for the desktop application, or pass process and DLL arguments for the CLI. The executable is standalone; the MSVC runtime is linked statically. Release availability depends on a maintainer pushing a version tag. SHA-256 checksums accompany each executable. Binaries are unsigned.

Requires an Intel/AMD x64 edition of Windows 10 version 1709 or later, or Windows 11, ARM64 targets are not supported.

## Desktop usage

1. Select a running executable, or type its executable name (for example `sample.exe`). Refresh updates the list.
2. Browse for a DLL matching the target (x64 or x86) or drop one DLL onto the window.
3. Enable **Wait for Process** if the target has not started. Newly detected targets receive 10 seconds to initialise.
4. Click **Inject DLL**. While waiting, the button requests cancellation. Once loading begins, it must complete before the app can close.
5. Enter a profile name and click **Add** to save the current inputs. Select a profile, change its name/inputs and click **Save edits** to update it. **Delete** removes the selected profile after confirmation.

Profiles identify targets by executable name. If multiple processes share that name, the first matching process in the system snapshot is used. Unsaved edits are not persisted. Settings use a temporary file and atomic replacement; avoid running multiple instances that edit profiles simultaneously.

## CLI usage

```powershell
.\dll-injector.exe sample.exe "C:\path\to\sample.dll"
```

The CLI retains the original behaviour: wait until the executable appears, allow 10 seconds for startup if waiting was needed, then inject. Use `--help` for usage. Press Ctrl+C to cancel waiting. In an interactive PowerShell session, use `Start-Process -Wait -PassThru` when you need to wait for completion and inspect the exit code; Windows treats the combined executable as a GUI application. Exit code 0 means the remote loader reported success; 1 means validation or injection failed. Success does not verify the DLL's application-specific behaviour.

## Security and limitations

The engine uses the original `OpenProcess` / `VirtualAllocEx` / `WriteProcessMemory` / `CreateRemoteThread` / `LoadLibraryW` approach. It runs with the caller's existing permissions. Protected or inaccessible processes fail with an error; the application does not elevate, enable debug privileges, bypass anti-cheat, or evade security controls. Only load trusted DLLs into targets you are authorised to modify. A DLL can crash or hang its target. A hanging loader cannot be safely cancelled, so the application retains its remote buffer and waits for completion.

## Build and test

Install Visual Studio 2022 Build Tools with **Desktop development with C++**, a Windows SDK and CMake. From a developer PowerShell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Output: `build/Release/dll-injector.exe` (desktop and CLI in one executable). For the 32-bit build use `-B build-x86 -A Win32`; its output is `build-x86/Release/dll-injector.exe` (released as `dll-injector-x86.exe`).
Tests cover CLI usage, missing DLL rejection, Unicode profile round-trips, corrupt settings rejection, and an actual load into the repository's own disposable test process. The smoke test checks that the payload appears in the target's module list. It never targets an unrelated application. Run `./tests/gui-smoke.ps1 -BinDir ./build/Release` in an interactive Windows session for hidden-window startup, validation and shutdown checks. For a manual GUI pass, verify browsing, file drops, profile CRUD/restart persistence, refresh, waiting/cancellation, access-denied errors and keyboard focus at your display scaling.

## Architecture

| Module | Responsibility |
| --- | --- |
| `src/gui.cpp` | Win32 controls, dark presentation, profiles and background work |
| `src/config.cpp` | Versioned UTF-8 profile storage in roaming AppData |
| `src/process.cpp` | Toolhelp enumeration and executable-name lookup |
| `src/engine.cpp` | DLL/target validation and shared LoadLibrary engine |
| `src/core.h` | Small shared data structures and module interfaces |
| `src/main.cpp` | GUI/CLI dispatch and terminal output attachment |
| `injector.cpp` | Compatible CLI argument handling |
| `resources/` | Original icon, normal-user manifest and 1.1.0 metadata |
| `tests/` | Disposable target, DLL and integration smoke test |

The GUI keeps process waiting and injection on one worker thread. Results return to the UI via a window message; the UI owns the controls and configuration. No worker updates controls directly.

## Releases and contributing

GitHub Actions builds and tests x64 and x86 Release binaries on pushes and pull requests. To publish a release, update `CMakeLists.txt`, `resources/app.rc`, `resources/app.manifest` and `CHANGELOG.md` consistently, commit, then push a matching version tag such as `v1.1.0`. A successful tagged build creates a GitHub Release with both standalone executables and SHA-256 checksums. Local builds do not publish anything.

Keep contributions focused, preserve CLI compatibility, and include reproduction steps and validation results. Security bypass and stealth features are outside this project's scope.

## License

[MIT](LICENSE).
