# Requires a GPU that can use fewer direct surfaces for the default long-GOP fixture.
param([string]$Clip = (Join-Path $PSScriptRoot '..\build\wallpapers\hoshimi-miyabi-1080p.mp4'))
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path "$PSScriptRoot\..\build\Litely.exe").Path
$clip = (Resolve-Path -LiteralPath $Clip).Path
if (Get-Process Litely -ErrorAction SilentlyContinue) { throw 'Exit Litely before this test.' }
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class UpdatePrompt {
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr w, out int pid);
    [DllImport("user32")] static extern bool PostMessage(IntPtr w, int msg, IntPtr a, IntPtr b);
    public static long Find(int pid, string title) {
        var w = FindWindow(title == "" ? "LitelyController" : "#32770", title == "" ? null : title);
        int owner;
        GetWindowThreadProcessId(w, out owner);
        return owner == pid ? w.ToInt64() : 0;
    }
    public static void Click(long w, int id) { PostMessage((IntPtr)w, id == 0 ? 16 : 273, (IntPtr)id, IntPtr.Zero); }
}
'@
$root = Join-Path ([IO.Path]::GetTempPath()) ("LitelyPrompt-" + [guid]::NewGuid())
$start = [Diagnostics.ProcessStartInfo]::new($exe, '--library')
$start.UseShellExecute = $false
$start.Environment['LOCALAPPDATA'] = $root
$start.Environment['TEMP'] = $root
$start.Environment['TMP'] = $root
$start.Environment['LITELY_TEST_SKIP_PERSONALIZATION'] = '1'
$start.Environment['LITELY_TEST_VISIBLE'] = '1'
$folder = New-Item -ItemType Directory (Join-Path $root 'Litely')
$ini = Join-Path $folder 'settings.ini'
try {
    foreach ($case in 'accept','relaunch','decline','direct','paused','forced') {
        $time = if ($case -eq 'direct') { 0 } else { 2 }
        $paused = [int]($case -eq 'paused')
        [void]$start.Environment.Remove('LITELY_PIPELINE')
        if ($case -eq 'forced') { $start.Environment['LITELY_PIPELINE'] = 'lean' }
        if ($case -ne 'relaunch') {
            @('[wallpaper]',"file=$clip","time=$time","paused=$paused",'[update]','check=0','installing=1.2.0') |
                Set-Content $ini -Encoding Unicode
            '## New' | Set-Content (Join-Path $folder 'whats-new.txt') -Encoding Ascii
        }
        $app = [Diagnostics.Process]::Start($start)
        try {
            for ($i = 0; $i -lt 100; $i++) {
                Start-Sleep -Milliseconds 100
                $window = [UpdatePrompt]::Find($app.Id, '')
                $notes = [UpdatePrompt]::Find($app.Id, "What's new in Litely")
                if ($window -and ($notes -or $case -eq 'relaunch')) { break }
            }
            if (!$window -or [bool]$notes -ne ($case -ne 'relaunch')) { throw "Unexpected update state for $case" }
            if ($notes) { [UpdatePrompt]::Click($notes, 1) }
            Start-Sleep -Seconds 3
            $offer = [UpdatePrompt]::Find($app.Id, 'Optimize playback')
            if ([bool]$offer -ne ($case -in 'accept','decline')) { throw "Unexpected prompt for $case" }
            if ($offer) {
                [UpdatePrompt]::Click($offer, $(if ($case -eq 'accept') { 1 } else { 2 }))
                Start-Sleep -Seconds 1
            }
            if ($app.HasExited -or [UpdatePrompt]::Find($app.Id, 'Optimize playback')) { throw "Bad dismissal for $case" }
            [UpdatePrompt]::Click($window, 0)
            if (!$app.WaitForExit(5000) -or $app.ExitCode) { throw "Bad exit for $case" }
            $settings = Get-Content $ini
            if ($settings -notcontains "file=$clip" -or $settings -notcontains "paused=$paused") { throw "Wallpaper changed for $case" }
            "PASS $case"
        } finally { if (!$app.HasExited) { $app.Kill(); $app.WaitForExit() } }
    }
} finally { Remove-Item -LiteralPath $root -Recurse -Force }
