# DLL Injector

A small native Windows app that loads a DLL into a running process. One standalone executable with a desktop interface and a command line, for 32-bit and 64-bit processes.

![DLL Injector](docs/screenshot.png)

## Features

- Loads into 32-bit and 64-bit processes from the same executable, and tells you when the DLL and process don't match.
- Pick a running process (with its ID), or type an executable name and wait for it to start.
- Saved profiles for targets you use often.
- Browse for the DLL or drop it on the window.
- Command line for scripts and shortcuts.
- No installer and no dependencies. Runs as a normal user and never asks for administrator rights.

## Download

Get `dll-injector.exe` from the [latest release](https://github.com/98freestyle/dll-injector/releases/latest). `SHA256SUMS.txt` next to it has the file's hash:

```powershell
Get-FileHash .\dll-injector.exe -Algorithm SHA256
```

Requires 64-bit Windows 10 or 11 (Intel or AMD).

The executable isn't code signed, so Windows SmartScreen may warn on first run (More info, then Run anyway). Some antivirus products flag DLL injectors in general. The source is here and every release is built by GitHub Actions from a tagged commit.

## Usage

1. Choose a process from the list, or type its executable name, for example `game.exe`. The refresh button updates the list.
2. Browse for the DLL, or drop it on the window. It must match the process: a 32-bit DLL for a 32-bit process, 64-bit for 64-bit.
3. Click **Inject**, or press Enter.

To catch a game as it starts, type its executable name, turn on **Wait for the process to start**, click **Inject**, then start the game. The DLL loads 10 seconds after the process appears. Click **Cancel** to stop waiting.

To save the current process, DLL and wait setting, type a name in the profile box and click the save button. Saving under an existing name updates that profile. Choose a saved profile to fill everything in again, or delete it with the delete button. Profiles are stored in `%APPDATA%\DllInjector\profiles.txt`.

To load into a process that runs as administrator, run DLL Injector as administrator.

### Command line

```
dll-injector.exe [options] <process.exe> <file.dll>
dll-injector.exe [options] --pid <id> <file.dll>

  --pid <id>         Target a process by ID instead of by executable name.
  --no-wait          Fail if the process is not running instead of waiting for it.
  --timeout <s>      Stop waiting for the process after this many seconds.
  --delay <s>        Seconds a process that was waited for gets to start up (default 10).
  -h, --help         Show this help.
```

By default it waits for the process to start. Exit codes: 0 loaded, 1 failed, 2 invalid arguments. In PowerShell, use `Start-Process -Wait -PassThru` to read the exit code, since the executable is a GUI app.

## Limitations

- Uses the standard `CreateRemoteThread` and `LoadLibraryW` method. It does not bypass anti-cheat or protected processes; don't use it on online games with anti-cheat.
- A DLL can crash or hang the process it is loaded into. Only load DLLs you trust.
- With several processes of the same name, a typed name or a profile uses the first one found. Pick from the list to choose a specific one.

## Building

Needs Visual Studio 2022 with **Desktop development with C++** (includes CMake).

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The executable is `build/Release/dll-injector.exe`. The tests build small 32-bit and 64-bit test processes and DLLs and load them into each other; they never touch other programs. `tests/gui-smoke.ps1 -BinDir build/Release` checks the desktop interface in an interactive session.

To release, set the version in `CMakeLists.txt`, add a matching section to `CHANGELOG.md`, and push a `v<version>` tag. GitHub Actions builds, tests and publishes the release.

## License

[MIT](LICENSE)
