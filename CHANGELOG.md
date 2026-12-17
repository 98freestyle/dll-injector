# Changelog

## 1.1.0

- Add a 32-bit build, `dll-injector-x86.exe`, for 32-bit (x86) targets such as older games.
- DLL and target validation now match the injector's own architecture.
- CI builds, tests and releases both x64 and x86 executables.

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
