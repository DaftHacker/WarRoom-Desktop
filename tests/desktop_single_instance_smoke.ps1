param([Parameter(Mandatory=$true)][string]$Executable)
$ErrorActionPreference = "Stop"
$Executable = (Resolve-Path $Executable).Path
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class SingleInstanceSmoke {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindow(string name, string title);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll")]
    public static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")]
    public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
}
'@
$processes = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
function Start-App {
    $process = Start-Process -FilePath $Executable -PassThru
    $processes.Add($process)
    return $process
}
function Wait-For([scriptblock]$Predicate, [string]$Failure, [int]$Seconds=15) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $value = & $Predicate
        if ($value) { return $value }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    foreach ($p in $processes) {
        $p.Refresh()
        Write-Host "Desktop process PID=$($p.Id) exited=$($p.HasExited) mainWindow=$($p.MainWindowHandle) title=$($p.MainWindowTitle)"
        if ($p.HasExited) { Write-Host "Exit code: $($p.ExitCode)" }
    }
    throw $Failure
}
function App-Window {
    # PowerShell can coerce a null string argument to an empty title. Match
    # the actual native class and fixed window title explicitly.
    return [SingleInstanceSmoke]::FindWindow("WarRoomDesktopWindow", "WarRoom")
}
function Window-Owner([IntPtr]$Window) {
    [uint32]$ownerPid = 0
    [void][SingleInstanceSmoke]::GetWindowThreadProcessId($Window, [ref]$ownerPid)
    return $ownerPid
}
function Assert-Exited($Process, [string]$Label) {
    if (!$Process.WaitForExit(15000)) { throw "$Label failed to exit" }
    if ($Process.ExitCode -ne 0) { throw "$Label exited with $($Process.ExitCode)" }
}
function Close-App($Process, [IntPtr]$Window) {
    [void][SingleInstanceSmoke]::PostMessage($Window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Assert-Exited $Process "Primary Desktop"
}
$gate = $null
try {
    if ((App-Window) -ne [IntPtr]::Zero) { throw "A preexisting Desktop window would invalidate this smoke test" }
    $one = Start-App
    $two = Start-App
    $window = Wait-For { $w = App-Window; if ($w -ne [IntPtr]::Zero) { $w } } "No Desktop window appeared"
    $ownerPid = Window-Owner $window
    if ($ownerPid -eq $one.Id) { $primary = $one; $secondary = $two }
    elseif ($ownerPid -eq $two.Id) { $primary = $two; $secondary = $one }
    else { throw "The window did not belong to either test process" }
    Assert-Exited $secondary "Simultaneous second launch"
    if ($primary.HasExited) { throw "Primary exited after secondary launch" }
    [void][SingleInstanceSmoke]::ShowWindowAsync($window, 6) # SW_MINIMIZE
    Wait-For { [SingleInstanceSmoke]::IsIconic($window) } "Could not minimize primary Desktop" | Out-Null
    $third = Start-App
    Assert-Exited $third "Second launch while minimized"
    Wait-For { ![SingleInstanceSmoke]::IsIconic($window) } "Secondary launch did not restore the original window" | Out-Null
    if ((Window-Owner (App-Window)) -ne $primary.Id) { throw "Secondary launch replaced the original window" }
    Close-App $primary $window

    # Exercise the same named update handoff used by the inherited updater
    # handle without installing anything or touching the packaged executable.
    $sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $created = $false
    $gate = [System.Threading.EventWaitHandle]::new($false, [System.Threading.EventResetMode]::ManualReset,
        "Local\WarRoomDesktop.Update.$sid", [ref]$created)
    if (!$created) { throw "Unexpected existing update gate" }
    $restart = Start-App
    Start-Sleep -Milliseconds 750
    if ($restart.HasExited -or (App-Window) -ne [IntPtr]::Zero) { throw "Desktop did not wait for the update handoff" }
    $gate.Dispose(); $gate = $null
    $newWindow = Wait-For { $w = App-Window; if ($w -ne [IntPtr]::Zero) { $w } } "Desktop did not reopen after update gate release"
    if ((Window-Owner $newWindow) -ne $restart.Id) { throw "Wrong restarted process" }
    Close-App $restart $newWindow
    Write-Host "Actual Desktop entrypoint: concurrent launch, restore, exit, update gate and restart passed."
} finally {
    if ($gate) { $gate.Dispose() }
    foreach ($process in $processes) {
        if (!$process.HasExited) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
        $process.Dispose()
    }
}
