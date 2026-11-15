param([Parameter(Mandatory=$true)][string]$BinDir)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class GuiSmoke {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll", EntryPoint="SendMessageW", CharSet=CharSet.Unicode)] public static extern IntPtr SetText(IntPtr window, uint msg, IntPtr wp, string value);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr window, StringBuilder value, int size);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint msg, IntPtr wp, IntPtr lp);
}
'@
if ([GuiSmoke]::FindWindow('DllInjectorWindow', 'DLL Injector') -ne [IntPtr]::Zero) { throw 'Close existing DLL Injector windows before testing' }
$gui = Start-Process -FilePath (Join-Path $BinDir 'dll-injector.exe') -WindowStyle Hidden -PassThru
try {
    $window = [IntPtr]::Zero
    for ($i=0; $i -lt 50 -and $window -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $window = [GuiSmoke]::FindWindow('DllInjectorWindow', 'DLL Injector')
    }
    if ($window -eq [IntPtr]::Zero) { throw 'GUI did not initialise' }
    # IDs mirror the GUI enum. Exercise validation without changing AppData.
    [void][GuiSmoke]::SetText([GuiSmoke]::GetDlgItem($window, 105), 0xC, [IntPtr]::Zero, 'sample.exe')
    [void][GuiSmoke]::SetText([GuiSmoke]::GetDlgItem($window, 107), 0xC, [IntPtr]::Zero, 'missing.dll')
    [void][GuiSmoke]::SendMessage($window, 0x111, [IntPtr]110, [IntPtr]::Zero)
    $message = New-Object Text.StringBuilder 1024
    [void][GuiSmoke]::GetWindowText([GuiSmoke]::GetDlgItem($window, 111), $message, 1024)
    if ($message.ToString() -notlike '*readable Windows DLL*') { throw "Unexpected validation: $message" }
    [void][GuiSmoke]::SendMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not $gui.WaitForExit(5000)) { throw 'GUI did not close' }
    if ($gui.ExitCode -ne 0) { throw 'GUI exited with an error' }
    Write-Output 'GUI startup, validation and clean shutdown passed.'
} finally {
    if (-not $gui.HasExited) { Stop-Process -Id $gui.Id }
}
