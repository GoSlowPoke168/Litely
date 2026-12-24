# Pause threshold: a window covering 92% of the desktop pauses Litely at 90% and below, not at "Fully covered".
# Uses a test copy (LOCALAPPDATA redirected, Windows wallpaper untouched). Stops a running Litely; minimizes windows and restores them.
param([string]$Clip = (Join-Path $PSScriptRoot '..\build\wallpapers\hoshimi-miyabi-1080p.mp4'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;using System.Runtime.InteropServices;using System.Text;
public static class CoverTest {
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, EnumProc f, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  static string Cls(IntPtr h){ var s=new StringBuilder(64); GetClassName(h,s,64); return s.ToString(); }
  public static int Surfaces(){ int n=0; EnumProc c=(h,l)=>{ if(Cls(h)=="LitelySurface")n++; return true; };
    EnumWindows((h,l)=>{ if(Cls(h)=="LitelySurface")n++; EnumChildWindows(h,c,IntPtr.Zero); return true; }, IntPtr.Zero); return n; }
  public static void Post(uint m, int a){ PostMessage(FindWindow("LitelyController",null),m,(IntPtr)a,IntPtr.Zero); }
  [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
  [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
  public static IntPtr Slider(){ var h=FindWindow("LitelyLibrary",null); return h==IntPtr.Zero?IntPtr.Zero:GetDlgItem(h,121); }
  public static void MoveLibrary(int x, int y){ SetWindowPos(FindWindow("LitelyLibrary",null),IntPtr.Zero,x,y,0,0,0x15); }
  public static void Key(IntPtr h, int vk){ PostMessage(h,0x100,(IntPtr)vk,IntPtr.Zero); PostMessage(h,0x101,(IntPtr)vk,IntPtr.Zero); }
  // Clicks the slider's track at a stop, using the card's layout: thumb centres 22 dip in from each edge, track 50 dip down.
  public static void ClickStop(IntPtr h, int percent){ RECT r; GetClientRect(h,out r); int dpi=(int)GetDpiForWindow(h); int w=r.R*96/dpi;
    int x=(22+(percent-10)*(w-44)/90)*dpi/96, y=50*dpi/96; var lp=(IntPtr)((y<<16)|(x&0xFFFF));
    PostMessage(h,0x201,(IntPtr)1,lp); PostMessage(h,0x202,IntPtr.Zero,lp); }
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
  public static void Close(){ PostMessage(FindWindow("LitelyController",null),0x10,IntPtr.Zero,IntPtr.Zero); }
  public static string Status(){ var h=FindWindow("LitelyController",null); if(h==IntPtr.Zero)return "(none)"; var s=new StringBuilder(256); GetWindowText(h,s,256); return s.ToString(); }
}
"@
# Per-monitor aware, so window sizes and posted click positions are real pixels.
[void][CoverTest]::SetProcessDpiAwarenessContext([IntPtr](-4))
$exe = Join-Path $PSScriptRoot '..\build\Litely.exe'
$clip = (Get-Item -LiteralPath $Clip).FullName
$data = Join-Path ([IO.Path]::GetTempPath()) ('LitelyCover-' + [Guid]::NewGuid())
$results = @()
function Check($name, $ok, $detail) { $script:results += [pscustomobject]@{ test = $name; pass = [bool]$ok; detail = "$detail" } }
$stopped = $false
function Pump($seconds) { $end = (Get-Date).AddSeconds($seconds); while ((Get-Date) -lt $end) { [Windows.Forms.Application]::DoEvents(); if ([CoverTest]::Status() -like '*stopped*') { $script:stopped = $true }; Start-Sleep -Milliseconds 20 } }
function Wait-Until([scriptblock]$ok, $seconds) { $end = (Get-Date).AddSeconds($seconds); while ((Get-Date) -lt $end) { if (& $ok) { return $true }; Pump 0.02 }; [bool](& $ok) }
function Wait-Status($want, $seconds) { Wait-Until { [CoverTest]::Status() -eq $want } $seconds }
function Still { Get-ChildItem (Join-Path $data 'Litely') -Filter 'wallpaper-*.bmp' | ? { $_.Name -notlike '*.preview.bmp' } | Select-Object -First 1 }
function Start-Copy($ini, $extra = @{}) {
  Remove-Item $data -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory (Join-Path $data 'Litely') | Out-Null
  Set-Content (Join-Path $data 'Litely\settings.ini') "[wallpaper]`r`nfile=$clip`r`npaused=0`r`ntime=0`r`n$ini" -Encoding Unicode
  $start = [Diagnostics.ProcessStartInfo]::new($exe, '--startup')
  $start.UseShellExecute = $false
  $start.Environment['LOCALAPPDATA'] = $data
  $start.Environment['LITELY_TEST_SKIP_PERSONALIZATION'] = '1'
  foreach ($k in $extra.Keys) { $start.Environment[$k] = $extra[$k] }
  $p = [Diagnostics.Process]::Start($start)
  if (-not (Wait-Status 'Litely - playing' 20)) { throw "Test copy never started playing: $([CoverTest]::Status())" }
  if (-not (Wait-Until { Still } 5)) { throw 'Test copy wrote no still' }
  $p
}
. "$PSScriptRoot\Read-TestSettings.ps1"
function Ini($key) {
  $lines = Read-TestSettings (Join-Path $data 'Litely\settings.ini')
  return ($lines -match "^$key=") -replace "^$key=", ''
}
function Stop-Copy($p) { [CoverTest]::Close(); if (-not $p.WaitForExit(10000)) { Check 'test copy exits on close' $false "pid $($p.Id)"; $p.Kill(); $p.WaitForExit() | Out-Null } }
# Waits for a new still, then for the player to close; a fade takes about 1 s between the two, a cut almost none.
function Watch-Close($before, $seconds) {
  $refreshed = Wait-Until { (Still).LastWriteTime -gt $before } $seconds
  $at = Get-Date
  $closed = Wait-Until { [CoverTest]::Surfaces() -eq 0 } 4
  @{ refreshed = $refreshed; closed = $closed; gap = ((Get-Date) - $at).TotalSeconds }
}
if (Get-Process Litely -ErrorAction SilentlyContinue) { throw 'Exit the running Litely before this test.' }
$shell = New-Object -ComObject Shell.Application
$form = $null
try {
  $shell.MinimizeAll(); Start-Sleep 1
  $area = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea
  $form = New-Object Windows.Forms.Form
  $form.FormBorderStyle = 'None'; $form.StartPosition = 'Manual'; $form.ShowInTaskbar = $false; $form.BackColor = 'DimGray'
  $form.Text = 'Litely cover threshold test'
  $form.SetBounds($area.Left, $area.Top, [int]($area.Width * 0.92), $area.Height)
  function Cover { $form.Show(); $form.Activate() }
  function Uncover { $form.Hide() }
  # A playing copy is given 1.5 s to (wrongly) pause; a pausing one is waited for.
  function Check-Cover($name, $want) {
    Cover
    $ok = if ($want -eq 'Litely - playing') { Pump 1.5; [CoverTest]::Status() -eq $want } else { Wait-Status $want 3 }
    Check "92% covered, $name" $ok ([CoverTest]::Status())
  }
  foreach ($case in @(@{ ini = 'coverPercent=100'; want = 'Litely - playing'; name = '100' },
                      @{ ini = 'coverPercent=90'; want = 'Litely - desktop covered'; name = '90' },
                      @{ ini = 'coverPercent=95'; want = 'Litely - playing'; name = '95 rounds to 100' },
                      @{ ini = 'coverPercent=5'; want = 'Litely - desktop covered'; name = '5 clamps to 10' })) {
    $p = Start-Copy $case.ini
    Check-Cover $case.name $case.want
    Uncover; Stop-Copy $p
  }
  # 80%: parked player kept on screen, no new still on cover; then a lock closes it with no fade.
  $p = Start-Copy 'coverPercent=80'
  $before = (Still).LastWriteTime
  Check-Cover '80' 'Litely - desktop covered'
  Pump 2.6
  Check '80: video window kept on the partly visible screen' ([CoverTest]::Surfaces() -ge 1) "surfaces $([CoverTest]::Surfaces())"
  Check '80: no new still on cover' ((Still).LastWriteTime -eq $before) "$before -> $((Still).LastWriteTime)"
  [CoverTest]::Post(0x2B1, 7)
  $c = Watch-Close $before 4
  Check 'locked with a strip showing: closes at once' ($c.refreshed -and $c.closed -and $c.gap -lt 0.4) ("refreshed {0}, closed {1} after {2:N2} s" -f $c.refreshed, $c.closed, $c.gap)
  [CoverTest]::Post(0x2B1, 8); Uncover
  Check '80: plays when unlocked and uncovered' (Wait-Status 'Litely - playing' 4) ([CoverTest]::Status())
  Stop-Copy $p
  # Closing the player with a strip of desktop showing fades onto the new still instead of cutting.
  foreach ($case in @(@{ name = 'Maximum savings'; ini = "coverPercent=80`r`nmaximumSavings=1"; env = @{} },
                      @{ name = 'Smooth resume release'; ini = 'coverPercent=80'; env = @{ LITELY_TEST_RELEASE_SECONDS = '1' } })) {
    $p = Start-Copy $case.ini $case.env
    $before = (Still).LastWriteTime
    Cover
    $c = Watch-Close $before 8
    Check "$($case.name): fades onto the new still, then closes" ($c.refreshed -and $c.closed -and $c.gap -ge 0.6) ("refreshed {0}, closed {1} after {2:N2} s" -f $c.refreshed, $c.closed, $c.gap)
    Check "$($case.name): status" ([CoverTest]::Status() -eq 'Litely - desktop covered') ([CoverTest]::Status())
    Uncover
    Check "$($case.name): plays when uncovered" (Wait-Status 'Litely - playing' 4) ([CoverTest]::Status())
    if ($case.name -eq 'Maximum savings') {
      Wait-Until { [CoverTest]::Surfaces() -ge 1 } 4 | Out-Null
      $before = (Still).LastWriteTime
      Cover
      $fading = Wait-Until { (Still).LastWriteTime -gt $before } 8
      Uncover
      $resumed = Wait-Status 'Litely - playing' 4
      Check 'uncovered mid-fade: plays' ($fading -and $resumed -and [CoverTest]::Surfaces() -ge 1) "$([CoverTest]::Status()), surfaces $([CoverTest]::Surfaces())"
      Pump 2
      Check 'uncovered mid-fade: keeps playing' ([CoverTest]::Status() -eq 'Litely - playing' -and [CoverTest]::Surfaces() -ge 1) "$([CoverTest]::Status()), surfaces $([CoverTest]::Surfaces())"
    }
    Stop-Copy $p
  }
  # No setting behaves like "Fully covered"; then the Settings slider's keys and clicks save and re-check at once.
  $p = Start-Copy ''
  Check-Cover 'no setting' 'Litely - playing'
  [CoverTest]::Post(0x111, 11)
  $found = Wait-Until { [CoverTest]::Slider() -ne [IntPtr]::Zero } 5
  Check 'slider exists' $found ''
  if ($found) {
    [CoverTest]::MoveLibrary($area.Left, $area.Top); Pump 0.5
    $slider = [CoverTest]::Slider()
    function Check-Saved($name, $want) { Check $name (Wait-Until { (Ini 'coverPercent') -eq $want } 2) (Ini 'coverPercent') }
    [CoverTest]::Key($slider, 0x25); [CoverTest]::Key($slider, 0x25)
    Check-Saved 'Left twice saves 80' '80'
    Check 'Left twice pauses the 92% covered desktop' (Wait-Status 'Litely - desktop covered' 3) ([CoverTest]::Status())
    [CoverTest]::Key($slider, 0x23)
    Check-Saved 'End saves 100' '100'
    Check 'End resumes' (Wait-Status 'Litely - playing' 3) ([CoverTest]::Status())
    [CoverTest]::Key($slider, 0x24)
    Check-Saved 'Home saves 10' '10'
    [CoverTest]::ClickStop($slider, 50)
    Check-Saved 'clicking the middle stop saves 50' '50'
    [CoverTest]::Key($slider, 0x20); Pump 0.5
    Check 'Space changes nothing' ((Ini 'coverPercent') -eq '50') (Ini 'coverPercent')
  }
  Uncover; Stop-Copy $p
  Check 'no playback error during the run' (-not $stopped) ''
} finally {
  if ($form) { $form.Close() }
  $shell.UndoMinimizeALL()
  Get-Process Litely -ErrorAction SilentlyContinue | ? { $_.Path -eq (Get-Item $exe).FullName } | Stop-Process -Force
  Remove-Item $data -Recurse -Force -ErrorAction SilentlyContinue
  $results | Format-Table -AutoSize | Out-String -Width 220
  "passed $(@($results | ? pass).Count) of $($results.Count)"
}
if (@($results | ? { -not $_.pass }).Count) { exit 1 }
