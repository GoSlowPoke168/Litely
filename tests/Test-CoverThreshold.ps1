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
function Wait-Status($want, $seconds) { $end = (Get-Date).AddSeconds($seconds); while ((Get-Date) -lt $end) { if ([CoverTest]::Status() -eq $want) { return $true }; Pump 0.1 }; $false }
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
  Pump 2
  $p
}
function Ini($key) { $line = Get-Content (Join-Path $data 'Litely\settings.ini') | ? { $_ -match "^$key=" }; "$line" -replace "^$key=", '' }
function Stop-Copy($p) { [CoverTest]::Close(); if (-not $p.WaitForExit(10000)) { Check 'test copy exits on close' $false "pid $($p.Id)"; $p.Kill(); $p.WaitForExit() | Out-Null } }
if (Get-Process Litely -ErrorAction SilentlyContinue) { throw 'Exit the running Litely before this test.' }
$shell = New-Object -ComObject Shell.Application
$form = $null
try {
  $shell.MinimizeAll(); Start-Sleep 2
  $area = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea
  $form = New-Object Windows.Forms.Form
  $form.FormBorderStyle = 'None'; $form.StartPosition = 'Manual'; $form.ShowInTaskbar = $false; $form.BackColor = 'DimGray'
  $form.Text = 'Litely cover threshold test'
  $form.SetBounds($area.Left, $area.Top, [int]($area.Width * 0.92), $area.Height)
  function Cover { $form.Show(); $form.Activate(); Pump 4 }
  function Uncover { $form.Hide(); Pump 0.5 }
  foreach ($case in @(@{ ini = ''; want = 'Litely - playing'; name = 'no setting' },
                      @{ ini = 'coverPercent=100'; want = 'Litely - playing'; name = '100' },
                      @{ ini = 'coverPercent=90'; want = 'Litely - desktop covered'; name = '90' },
                      @{ ini = 'coverPercent=95'; want = 'Litely - playing'; name = '95 rounds to 100' },
                      @{ ini = 'coverPercent=5'; want = 'Litely - desktop covered'; name = '5 clamps to 10' },
                      @{ ini = 'coverPercent=80'; want = 'Litely - desktop covered'; name = '80' })) {
    $p = Start-Copy $case.ini
    $before = (Still).LastWriteTime
    Cover
    $status = [CoverTest]::Status()
    Check "92% covered, $($case.name)" ($status -eq $case.want) $status
    if ($case.name -eq '80') {
      Check '80: video window kept on the partly visible screen' ([CoverTest]::Surfaces() -ge 1) "surfaces $([CoverTest]::Surfaces())"
      Check '80: no new still on cover' ((Still).LastWriteTime -eq $before) "$before -> $((Still).LastWriteTime)"
      Uncover
      Check '80: plays again when uncovered' (Wait-Status 'Litely - playing' 3) ([CoverTest]::Status())
    } else { Uncover }
    Stop-Copy $p
  }
  # Closing the player with a strip of desktop showing fades onto the new still instead of cutting to an older one.
  foreach ($case in @(@{ name = 'Maximum savings'; ini = "coverPercent=80`r`nmaximumSavings=1"; env = @{}; during = 4.5; after = 5 },
                      @{ name = 'Smooth resume release'; ini = 'coverPercent=80'; env = @{ LITELY_TEST_RELEASE_SECONDS = '4' }; during = 8; after = 5 })) {
    $p = Start-Copy $case.ini $case.env
    $before = (Still).LastWriteTime
    $form.Show(); $form.Activate(); Pump $case.during
    Check "$($case.name): player still fading in after the new still" ([CoverTest]::Surfaces() -ge 1) "surfaces $([CoverTest]::Surfaces()) at $($case.during) s"
    Pump $case.after
    Check "$($case.name): player closed after the fade" ([CoverTest]::Surfaces() -eq 0) "surfaces $([CoverTest]::Surfaces())"
    Check "$($case.name): still refreshed" ((Still).LastWriteTime -gt $before) "$before -> $((Still).LastWriteTime)"
    Check "$($case.name): status" ([CoverTest]::Status() -eq 'Litely - desktop covered') ([CoverTest]::Status())
    Uncover
    Check "$($case.name): plays when uncovered" (Wait-Status 'Litely - playing' 4) ([CoverTest]::Status())
    Stop-Copy $p
  }
  $p = Start-Copy "coverPercent=80`r`nmaximumSavings=1"
  $form.Show(); $form.Activate(); Pump 4.5
  Uncover
  $resumed = Wait-Status 'Litely - playing' 4
  Check 'uncovered mid-fade: plays' ($resumed -and [CoverTest]::Surfaces() -ge 1) "$([CoverTest]::Status()), surfaces $([CoverTest]::Surfaces())"
  Pump 5
  Check 'uncovered mid-fade: keeps playing' ([CoverTest]::Status() -eq 'Litely - playing' -and [CoverTest]::Surfaces() -ge 1) "$([CoverTest]::Status()), surfaces $([CoverTest]::Surfaces())"
  Stop-Copy $p
  # A locked screen shows nothing, so the player closes at once instead of fading.
  $p = Start-Copy 'coverPercent=80'
  $form.Show(); $form.Activate(); Pump 4
  [CoverTest]::Post(0x2B1, 7); Pump 2
  Check 'locked with a strip showing: closes at once' ([CoverTest]::Surfaces() -eq 0) "surfaces $([CoverTest]::Surfaces())"
  [CoverTest]::Post(0x2B1, 8); Uncover
  Check 'unlocked: plays' (Wait-Status 'Litely - playing' 4) ([CoverTest]::Status())
  Stop-Copy $p
  # The Settings slider: keys and a click save the threshold and re-check coverage at once.
  $p = Start-Copy ''
  $form.Show(); $form.Activate(); Pump 3
  [CoverTest]::Post(0x111, 11); Pump 3
  [CoverTest]::MoveLibrary($area.Left, $area.Top); Pump 1
  $slider = [CoverTest]::Slider()
  Check 'slider exists' ($slider -ne [IntPtr]::Zero) ''
  if ($slider -ne [IntPtr]::Zero) {
    [CoverTest]::Key($slider, 0x25); [CoverTest]::Key($slider, 0x25); Pump 0.5
    Check 'Left twice saves 80' ((Ini 'coverPercent') -eq '80') (Ini 'coverPercent')
    Check 'Left twice pauses the 92% covered desktop' (Wait-Status 'Litely - desktop covered' 3) ([CoverTest]::Status())
    [CoverTest]::Key($slider, 0x23); Pump 0.5
    Check 'End saves 100' ((Ini 'coverPercent') -eq '100') (Ini 'coverPercent')
    Check 'End resumes' (Wait-Status 'Litely - playing' 3) ([CoverTest]::Status())
    [CoverTest]::Key($slider, 0x24); Pump 0.5
    Check 'Home saves 10' ((Ini 'coverPercent') -eq '10') (Ini 'coverPercent')
    [CoverTest]::ClickStop($slider, 50); Pump 0.5
    Check 'clicking the middle stop saves 50' ((Ini 'coverPercent') -eq '50') (Ini 'coverPercent')
    [CoverTest]::Key($slider, 0x20); Pump 0.5
    Check 'Space changes nothing' ((Ini 'coverPercent') -eq '50') (Ini 'coverPercent')
  }
  Stop-Copy $p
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
