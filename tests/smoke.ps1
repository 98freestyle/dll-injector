param([Parameter(Mandatory=$true)][string]$BinDir)
$ErrorActionPreference = 'Stop'
# A 32-bit CTest host redirects System32. Module inspection needs a 64-bit shell.
if (-not [Environment]::Is64BitProcess) {
    & "$env:WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath -BinDir $BinDir
    exit $LASTEXITCODE
}
$target = Start-Process -FilePath (Join-Path $BinDir 'test-target.exe') -WindowStyle Hidden -PassThru
try {
    $arguments = 'test-target.exe "' + (Join-Path $BinDir 'test-payload.dll') + '"'
    $injector = Start-Process -FilePath (Join-Path $BinDir 'dll-injector.exe') -ArgumentList $arguments -Wait -PassThru -WindowStyle Hidden
    if ($injector.ExitCode -ne 0) { throw 'Injection failed' }
    $fresh = Get-Process -Id $target.Id
    $modules = @($fresh.Modules | ForEach-Object { $_.ModuleName })
    if ('test-payload.dll' -notin $modules) { throw "Payload was not found in target modules (x64=$([Environment]::Is64BitProcess), target=$($target.Id), modules=$modules)" }
} finally {
    if (-not $target.HasExited) { Stop-Process -Id $target.Id }
}
