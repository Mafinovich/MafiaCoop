# Pictures of the running game windows, behind others too: <out>-host.png and <out>-client.png
#   powershell -File tools\scripts\shot.ps1 <out without extension>
param([Parameter(Mandatory)][string]$Out)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class GameShot {
    public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
}
'@
[void][GameShot]::SetThreadDpiAwarenessContext([IntPtr](-4))
foreach ($game in Get-CimInstance Win32_Process -Filter "Name='Game.exe'") {
    $window = (Get-Process -Id $game.ProcessId).MainWindowHandle
    if ($window -eq [IntPtr]::Zero) { continue }
    $who = if ($game.CommandLine -match "-coop client.*-nick (\S+)") { $Matches[1] } elseif ($game.CommandLine -match "-coop host") { "host" } else { "other" }
    $r = New-Object GameShot+RECT
    [void][GameShot]::GetWindowRect($window, [ref]$r)
    $bitmap = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap); $dc = $graphics.GetHdc()
    [void][GameShot]::PrintWindow($window, $dc, 2)
    $graphics.ReleaseHdc($dc); $graphics.Dispose()
    $bitmap.Save("$Out-$who.png"); $bitmap.Dispose()
    Write-Host "$Out-$who.png"
}
