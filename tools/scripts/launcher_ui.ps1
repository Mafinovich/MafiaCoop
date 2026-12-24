<#
Drives the launcher without taking the mouse or the keyboard, and takes pictures of it:
  launcher_ui.ps1 "set:HostAddressBox=127.0.0.1" "click:JoinButton" "wait:1500" "shot:C:\temp\full.png" "text:JoinMessageTitle" "close"
The names are the x:Name ones of launcher/MainWindow.xaml. A launcher already open is used, else a new one starts. -Exe: which.
#>
[CmdletBinding(PositionalBinding = $false)]
param([string]$Exe, [Parameter(ValueFromRemainingArguments = $true)][string[]]$Steps)
$ErrorActionPreference = "Stop"
if (-not $Exe) { $Exe = "$PSScriptRoot\..\..\MafiaDev\MafiaCoop.exe" }
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Shot {
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out R r);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public struct R { public int L, T, Rt, B; }
}
'@
[void][Shot]::SetProcessDPIAware()
$full = (Resolve-Path $Exe).Path
$process = Get-Process MafiaCoop -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $full } | Select-Object -First 1
if (-not $process) { $process = Start-Process $full -PassThru }
for ($i = 0; $i -lt 50 -and $process.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 200; $process.Refresh() }
$window = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
function Find([string]$name) {
    $by = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty, $name)
    $found = $window.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $by)
    if (-not $found) { throw "no $name in the window" }
    $found
}
foreach ($step in $Steps) {
    $verb, $what = $step -split ":", 2
    switch ($verb) {
        "set" { $name, $value = $what -split "=", 2; (Find $name).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue($value) }
        "click" { (Find $what).GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke() }
        "wait" { Start-Sleep -Milliseconds ([int]$what) }
        "text" { try { "$what = $((Find $what).Current.Name)" } catch { "$what is hidden" } }
        "close" { [void]$process.CloseMainWindow() }
        "shot" {
            $r = New-Object Shot+R; [void][Shot]::GetWindowRect($process.MainWindowHandle, [ref]$r)
            $image = New-Object System.Drawing.Bitmap ($r.Rt - $r.L), ($r.B - $r.T)
            $g = [System.Drawing.Graphics]::FromImage($image); $dc = $g.GetHdc()
            [void][Shot]::PrintWindow($process.MainWindowHandle, $dc, 2); $g.ReleaseHdc($dc); $g.Dispose()
            $image.Save($what); $image.Dispose()
        }
    }
}
