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
$t = Start-Process conhost.exe -ArgumentList "$(Resolve-Path .\out\windows\bin\bloodflow.exe) --demo fixtures" -PassThru
Start-Sleep 5; Look 'terminal'
[System.Windows.Forms.SendKeys]::SendWait('^k'); Start-Sleep 1; Look 'terminal-palette'
[System.Windows.Forms.SendKeys]::SendWait('{ESC}'); Start-Sleep 1; [System.Windows.Forms.SendKeys]::SendWait('{ENTER}'); Start-Sleep 2; Look 'terminal-playing'
[System.Windows.Forms.SendKeys]::SendWait('q'); Start-Sleep 2
"terminal exited=$($t.HasExited)"
$e = [char]27
$signs = 0x258c,0x25c6,0x2192,0x25ba,0x2026,0x2588,0x2665,0x2014,0x23f8,0x23ee,0x23ed,0x25cb,0x25a0,0x2591 | ForEach-Object { "$_ $e[38;2;38;148;254m$([char]$_)$e[0m   $e[1m$([char]$_)$e[0m end" }
[IO.File]::WriteAllText("$PWD\out\signs.txt", ($signs -join "`r`n"), (New-Object Text.UTF8Encoding $false))
$t = Start-Process conhost.exe -ArgumentList "pwsh -NoProfile -Command [Console]::OutputEncoding=[Text.Encoding]::UTF8;[Console]::Write([IO.File]::ReadAllText('$PWD\out\signs.txt'));Start-Sleep 20" -PassThru
Start-Sleep 5; Look 'signs-console'; $t.Kill()
Start-Process wt.exe -ArgumentList "-w new $(Resolve-Path .\out\windows\bin\bloodflow.exe) --demo $PWD\fixtures" -ErrorAction SilentlyContinue
Start-Sleep 6; Look 'terminal-wt'
Get-Process bloodflow -ErrorAction SilentlyContinue | Stop-Process
exit 0
