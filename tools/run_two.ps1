<#
Starts the two test windows of MafiaCoop: the host centred on the primary monitor, the client centred on the second.
With a single monitor: the host in the top left corner, the client in the bottom right.

  .\tools\run_two.ps1                       # host + client
  .\tools\run_two.ps1 -Build                # rebuild the mod first
  .\tools\run_two.ps1 -Mission freeitaly    # past the menu into a walk or a ride (dev_tools.cpp)
  .\tools\run_two.ps1 -Police off           # Free Ride without police (needs -police in the mod)
  .\tools\run_two.ps1 -Mode story          # the host lets one player in, not three
  .\tools\run_two.ps1 -HostOnly
  .\tools\run_two.ps1 -Folder build\test_new  # another copy of the game than MafiaDev
  .\tools\run_two.ps1 -ClientOnly           # the client again, the host plays on (late join, coming back)

The windows it started before are closed first (-ClientOnly: the client's); with any other Game.exe running it does nothing. The games open behind the window in front
(-Front: they come to the front as usual). -Mission is the host's, the client learns it from the host. -Mission and -Police are passed to the game as
"-autostart <mission>" and "-police on|off"; the mod ignores arguments it does not know.
#>
param(
    [string]$Mission = "",
    [ValidateSet("", "on", "off")][string]$Police = "",
    [ValidateSet("walk", "story")][string]$Mode = "walk",
    [switch]$Build,
    [switch]$HostOnly,
    [switch]$ClientOnly,
    [switch]$Front,
    [string]$Folder = "",
    [string]$HostNick = "Player1",
    [string]$ClientNick = "Player2"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$game = if ($Folder) { (Resolve-Path $Folder).Path } else { Join-Path $root "MafiaDev" }
$exe = Join-Path $game "Game.exe"

Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CoopWindow {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hWnd, IntPtr pid);
    [DllImport("user32.dll")] static extern bool AttachThreadInput(uint from, uint to, bool attach);
    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    // Only the thread in front may choose who is next: ours joins it for a moment
    public static void GiveBack(IntPtr window) {
        IntPtr front = GetForegroundWindow();
        if (window == IntPtr.Zero || front == window) return;
        uint theirs = GetWindowThreadProcessId(front, IntPtr.Zero), ours = GetCurrentThreadId();
        AttachThreadInput(ours, theirs, true);
        SetForegroundWindow(window);
        AttachThreadInput(ours, theirs, false);
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    public struct RECT { public int Left, Top, Right, Bottom; }
}
'@

function Wait-Window([System.Diagnostics.Process]$process) {
    for ($i = 0; $i -lt 120; $i++) {
        $process.Refresh()
        if ($process.HasExited) { throw "Game.exe (pid $($process.Id)) exited during start-up" }
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) { return $process.MainWindowHandle }
        Start-Sleep -Milliseconds 250
    }
    throw "no window from Game.exe (pid $($process.Id)) after 30 s"
}

# Centres the window on its monitor. A monitor of another scale may resize the window as it arrives, so it is
# measured and placed again there.
function Move-Window([IntPtr]$hwnd, [string]$who) {
    # Real pixels on every monitor, not ones scaled for this process (PER_MONITOR_AWARE_V2)
    [void][CoopWindow]::SetThreadDpiAwarenessContext([IntPtr](-4))
    $primary = [System.Windows.Forms.Screen]::PrimaryScreen
    $second = [System.Windows.Forms.Screen]::AllScreens | Where-Object { -not $_.Primary } | Select-Object -First 1
    $screen = if ($who -eq "client" -and $second) { $second } else { $primary }
    $work = $screen.WorkingArea
    for ($pass = 0; $pass -lt 2; $pass++) {
        $rect = New-Object CoopWindow+RECT
        [void][CoopWindow]::GetWindowRect($hwnd, [ref]$rect)
        $width = $rect.Right - $rect.Left
        $height = $rect.Bottom - $rect.Top
        if ($second) {
            $x = $work.Left + [Math]::Max(0, [int](($work.Width - $width) / 2))
            $y = $work.Top + [Math]::Max(0, [int](($work.Height - $height) / 2))
        }
        elseif ($who -eq "host") { $x = $work.Left; $y = $work.Top }
        else { $x = $work.Right - $width; $y = $work.Bottom - $height }
        [void][CoopWindow]::SetWindowPos($hwnd, [IntPtr]::Zero, $x, $y, 0, 0, 0x0015)  # NOSIZE | NOZORDER | NOACTIVATE
        Start-Sleep -Milliseconds 200
    }
    Write-Host "$who window: $($width)x$($height) at ($x, $y) on $($screen.DeviceName)"
}

# cmake from PATH, else the one that comes with Visual Studio
function Find-CMake {
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $found = Get-Item "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $found) { throw "cmake not found" }
    return $found.FullName
}

function Start-Game([string[]]$arguments, [string]$who) {
    $all = $arguments
    if (-not $Front) { $all += @("-background", "1") }
    if ($Mission) { $all += @("-autostart", $(if ($who -eq "host") { $Mission } else { "host" })) }  # a client asks its host
    if ($Police) { $all += @("-police", $Police) }
    $front = [CoopWindow]::GetForegroundWindow()
    $process = Start-Process -FilePath $exe -WorkingDirectory $game -ArgumentList $all -PassThru
    Add-Content $started "$($process.Id) $($process.StartTime.Ticks)"
    Move-Window (Wait-Window $process) $who
    if (-not $Front) { [CoopWindow]::GiveBack($front) }
    Write-Host "$who : pid $($process.Id) $($all -join ' ')"
}

# Only the games started from here are closed: "<pid> <start>" a line. Somebody may be playing in the same folder.
$started = Join-Path $root "build\run_two.pids"
$ours = @(if (Test-Path $started) { Get-Content $started })
$running = @(Get-Process Game -ErrorAction SilentlyContinue)
$foreign = @($running | Where-Object { $ours -notcontains "$($_.Id) $($_.StartTime.Ticks)" })
if ($foreign) { throw "Game.exe not started by run_two is running (pid $($foreign.Id -join ', ')): nothing closed, nothing started" }
$running | Where-Object { -not $ClientOnly -or (Get-CimInstance Win32_Process -Filter "ProcessId=$($_.Id)").CommandLine -match "-coop client" } |
    ForEach-Object { Stop-Process -Id $_.Id -Force }
Start-Sleep -Milliseconds 800

if ($Build) {
    & (Find-CMake) --build (Join-Path $root "build") --config RelWithDebInfo
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
}

if (-not $ClientOnly) {
    Remove-Item (Join-Path $game "MafiaCoop*.log") -ErrorAction SilentlyContinue
    Start-Game @("-coop", "host", "-mode", $Mode, "-nick", $HostNick) "host"
}
if (-not $HostOnly) {
    if (-not $ClientOnly) { Start-Sleep -Seconds 4 }  # the host should be listening before the client connects
    Start-Game @("-coop", "client", "-connect", "127.0.0.1", "-nick", $ClientNick) "client"
}
