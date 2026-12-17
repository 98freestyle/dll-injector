param([Parameter(Mandatory=$true)][string]$BinDir, [ValidateSet('x64','x86')][string]$Arch = 'x64')
$ErrorActionPreference = 'Stop'
# Module inspection only sees modules of the shell's own bitness, so match the target's.
$want64 = $Arch -eq 'x64'
if ([Environment]::Is64BitProcess -ne $want64) {
    $shell = if ($want64) { "$env:WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe" } else { "$env:WINDIR\SysWOW64\WindowsPowerShell\v1.0\powershell.exe" }
    & $shell -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath -BinDir $BinDir -Arch $Arch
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
