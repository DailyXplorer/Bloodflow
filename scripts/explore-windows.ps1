$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class U {
  public delegate bool Each(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(Each e, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [StructLayout(LayoutKind.Sequential)] public struct R { public int l, t, r, b; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int t, bool p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
"@
[U]::SetProcessDPIAware() | Out-Null
$out = "$PWD\out\looks"
New-Item -ItemType Directory -Force $out | Out-Null

function Look($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $bmp.Save("$out\$name.png"); $g.Dispose(); $bmp.Dispose()
}
function Windows-Of($id) {
  $list = New-Object System.Collections.ArrayList
  [U]::EnumWindows({ param($h, $l) $p = 0; [U]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
    if ($p -eq $id) { $t = New-Object Text.StringBuilder 256; $c = New-Object Text.StringBuilder 256; $r = New-Object U+R
      [U]::GetWindowTextW($h, $t, 256) | Out-Null; [U]::GetClassNameW($h, $c, 256) | Out-Null; [U]::GetWindowRect($h, [ref]$r) | Out-Null
      $list.Add([pscustomobject]@{ h = $h; title = "$t"; class = "$c"; visible = [U]::IsWindowVisible($h); rect = "$($r.l),$($r.t),$($r.r),$($r.b)"; l=$r.l; t=$r.t; r=$r.r; b=$r.b }) | Out-Null }
    $true }, [IntPtr]::Zero) | Out-Null
  $list
}
function Click($x, $y) { [U]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 200; [U]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [U]::mouse_event(4,0,0,0,[UIntPtr]::Zero) }
function Cpu($p, $s) { $p.Refresh(); $a = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep $s; $p.Refresh(); "{0:n0} ms cpu in {1} s, {2:n0} MB" -f ($p.TotalProcessorTime.TotalMilliseconds - $a), $s, ($p.WorkingSet64 / 1MB) }

"screen $([System.Windows.Forms.SystemInformation]::VirtualScreen)"
$gui = Resolve-Path .\out\windows\bin\bloodflow-gui.exe
$p = Start-Process $gui -PassThru
Start-Sleep 12
"live: exited=$($p.HasExited) code=$($p.ExitCode)"
Windows-Of $p.Id | Format-Table -AutoSize | Out-String -Width 200
Look 'live'
"live idle: $(Cpu $p 10)"
$w = Windows-Of $p.Id | Where-Object { $_.visible -and $_.title -eq 'Bloodflow' } | Select-Object -First 1
if ($w) {
  [U]::MoveWindow($w.h, 0, 0, 1000, 700, $true) | Out-Null; Start-Sleep 2; Look 'live-moved'
  [U]::SetForegroundWindow($w.h) | Out-Null
  [System.Windows.Forms.SendKeys]::SendWait('^k'); Start-Sleep 2; Look 'live-palette'
  [System.Windows.Forms.SendKeys]::SendWait('sign in'); Start-Sleep 2; Look 'live-typed'
  [System.Windows.Forms.SendKeys]::SendWait('{ESC}'); Start-Sleep 1
  [U]::ShowWindow($w.h, 6) | Out-Null; Start-Sleep 2; "minimized idle: $(Cpu $p 10)"
  [U]::ShowWindow($w.h, 9) | Out-Null; Start-Sleep 2; Look 'live-restored'
  [U]::ShowWindow($w.h, 3) | Out-Null; Start-Sleep 2; Look 'live-maximized'
  $m = Windows-Of $p.Id | Where-Object { $_.h -eq $w.h }
  Click ($m.l + 60) ($m.b - 40); Start-Sleep 12; Look 'live-signin'
  Get-Process bloodflow-signin -ErrorAction SilentlyContinue | ForEach-Object { Windows-Of $_.Id | Format-Table -AutoSize | Out-String -Width 200 }
}
Get-Process bloodflow* | Format-Table Name, Id, Path | Out-String -Width 200
if (!$p.HasExited) { $p.CloseMainWindow(); Start-Sleep 3; "closed: exited=$($p.HasExited) code=$($p.ExitCode)" }
Start-Sleep 1
"left: $(Get-Process bloodflow* | ForEach-Object Name)"
Get-ChildItem "$env:APPDATA\bloodflow", "$env:LOCALAPPDATA\bloodflow" -Recurse -Depth 2 -ErrorAction SilentlyContinue | Select-Object -First 30 FullName, Length | Format-Table -AutoSize | Out-String -Width 200

$p = Start-Process $gui -ArgumentList '--demo', 'fixtures' -PassThru
Start-Sleep 6; Look 'demo'; "demo playing: $(Cpu $p 10)"
[System.Windows.Forms.SendKeys]::SendWait(' '); Start-Sleep 3; Look 'demo-space'; "demo after space: $(Cpu $p 5)"
$p.CloseMainWindow() | Out-Null; Start-Sleep 2; "demo exited=$($p.HasExited) code=$($p.ExitCode)"; if (!$p.HasExited) { $p.Kill() }

$t = Start-Process conhost.exe -ArgumentList "$(Resolve-Path .\out\windows\bin\bloodflow.exe) --demo fixtures" -PassThru
Start-Sleep 5; Look 'terminal'
[System.Windows.Forms.SendKeys]::SendWait('^k'); Start-Sleep 1; Look 'terminal-palette'
[System.Windows.Forms.SendKeys]::SendWait('{ESC}'); Start-Sleep 1; [System.Windows.Forms.SendKeys]::SendWait('q'); Start-Sleep 2
"terminal exited=$($t.HasExited)"
Look 'desktop-after'
exit 0
