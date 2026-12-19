# Starts a disposable target, injects a payload into it by process ID and checks the result:
# the payload must appear in the target's module list, or with -ExpectFailure the injector
# must fail and leave the payload unloaded.
param(
    [Parameter(Mandatory = $true)][string]$Injector,
    [Parameter(Mandatory = $true)][string]$Target,
    [Parameter(Mandatory = $true)][string]$Payload,
    [ValidateSet('x64', 'x86')][string]$Arch = 'x64',
    [switch]$ExpectFailure
)
$ErrorActionPreference = 'Stop'

# A process only lists modules of its own bitness, so run under a shell that matches the target.
$want64 = $Arch -eq 'x64'
if ([Environment]::Is64BitProcess -ne $want64) {
    $shell = if ($want64) { "$env:WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe" }
             else { "$env:WINDIR\SysWOW64\WindowsPowerShell\v1.0\powershell.exe" }
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath,
                   '-Injector', $Injector, '-Target', $Target, '-Payload', $Payload, '-Arch', $Arch)
    if ($ExpectFailure) { $arguments += '-ExpectFailure' }
    & $shell @arguments
    exit $LASTEXITCODE
}

$name = [IO.Path]::GetFileName($Payload)
$process = Start-Process -FilePath $Target -WindowStyle Hidden -PassThru
try {
    # Let the target finish loading its own modules.
    Start-Sleep -Milliseconds 500
    $injection = Start-Process -FilePath $Injector -ArgumentList @('--pid', $process.Id, "`"$Payload`"") `
        -Wait -PassThru -WindowStyle Hidden
    $modules = @((Get-Process -Id $process.Id).Modules | ForEach-Object { $_.ModuleName })
    $loaded = $name -in $modules
    if ($ExpectFailure) {
        if ($injection.ExitCode -eq 0) { throw 'The injector reported success for a mismatched DLL.' }
        if ($loaded) { throw "$name was loaded despite the failure." }
    } else {
        if ($injection.ExitCode -ne 0) { throw "The injector failed with exit code $($injection.ExitCode)." }
        if (-not $loaded) { throw "$name is not in the target's modules: $modules" }
    }
} finally {
    if (-not $process.HasExited) { Stop-Process -Id $process.Id }
}
