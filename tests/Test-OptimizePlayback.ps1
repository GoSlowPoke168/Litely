# Run with a GPU that supports direct playback of the two default originals.
param([string]$Clip = (Join-Path $PSScriptRoot '..\build\wallpapers\hoshimi-miyabi-1080p.mp4'))
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path "$PSScriptRoot\..\build\Litely.exe").Path
$clip = (Resolve-Path -LiteralPath $Clip).Path
$version = (Get-Item $exe).VersionInfo.ProductVersion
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
    $other = (Resolve-Path "$PSScriptRoot\..\build\wallpapers\furina-in-the-void4k-1080p.mp4").Path
    $library = Join-Path $folder 'library.txt'
    $bad = Join-Path $root 'unsupported.mp4'
    'bad' | Set-Content $bad
    $originals = @($clip,$other)
    $before = (Get-FileHash -LiteralPath $originals).Hash
    foreach ($case in 'empty','updated','decline','forced','stop','accept','relaunch','existing') {
        $paused = [int]($case -in 'accept','relaunch')
        $active = if ($case -eq 'empty') { '' } else { $clip }
        if ($case -notin 'relaunch','existing') {
            $items = if ($case -eq 'empty') { @($bad) } else { @($clip,$other,$bad,$clip) }
            $items | Set-Content $library -Encoding Unicode
        }
        [void]$start.Environment.Remove('LITELY_PIPELINE')
        if ($case -eq 'forced') { $start.Environment['LITELY_PIPELINE'] = 'lean' }
        if ($case -ne 'relaunch') {
            @('[wallpaper]',"file=$active","time=2","paused=$paused",'[update]','check=0',"installing=$version","from=$(if ($case -eq 'updated') { '1.2.0.0' } else { '1.1.0.0' })") |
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
            $expect = $case -in 'accept','decline','stop'
            for ($i=0; $i -lt $(if ($expect) { 150 } else { 40 }); $i++) {
                Start-Sleep -Milliseconds 100
                $offer = [UpdatePrompt]::Find($app.Id, 'Optimize playback')
                if ($offer) { break }
            }
            if ([bool]$offer -ne $expect) { throw "Unexpected prompt for $case" }
            if ($offer) {
                [UpdatePrompt]::Click($offer, $(if ($case -eq 'decline') { 2 } else { 1 }))
                if ($case -eq 'stop') {
                    Start-Sleep -Milliseconds 150
                    [UpdatePrompt]::Click($offer, 2)
                    # Closing waits up to 5 s for the converter to stop.
                    for ($i=0; $i -lt 60 -and [UpdatePrompt]::Find($app.Id, 'Optimize playback'); $i++) { Start-Sleep -Milliseconds 100 }
                }
                if ($case -eq 'accept') {
                    for ($i=0; $i -lt 600; $i++) {
                        Start-Sleep -Milliseconds 200
                        $done = [UpdatePrompt]::Find($app.Id, 'Optimization complete')
                        if ($done) { break }
                    }
                    if (!$done) { throw 'No completion notice' }
                    [UpdatePrompt]::Click($done, 1)
                }
                Start-Sleep -Seconds 1
            }
            if ($app.HasExited) { throw "Unexpected exit for $case ($($app.ExitCode))" }
            if ([UpdatePrompt]::Find($app.Id, 'Optimize playback') -or [UpdatePrompt]::Find($app.Id, 'Optimization complete')) { throw "Bad dismissal for $case" }
            [UpdatePrompt]::Click($window, 0)
            if (!$app.WaitForExit(5000) -or $app.ExitCode) { throw "Bad exit for $case" }
            $settings = Get-Content $ini
            if ($settings -notcontains "file=$active" -or $settings -notcontains "paused=$paused") { throw "Wallpaper changed for $case" }
            $saved = Get-Content $library
            $copies = @($saved | Where-Object { $_ -like '*-original-lowmem.mp4' })
            $wanted = if ($case -in 'accept','relaunch','existing') { 2 } else { 0 }
            if ($copies.Count -ne $wanted -or ($copies | Where-Object { !(Test-Path -LiteralPath $_) })) { throw "Wrong copies for $case" }
            if ($case -ne 'empty' -and ($originals | Where-Object { $_ -notin $saved })) { throw 'Original removed' }
            if (Get-ChildItem $folder -Recurse -Filter '*.part') { throw "Partial file after $case" }
            if (Compare-Object $before (Get-FileHash -LiteralPath $originals).Hash) { throw 'Original changed' }
            "PASS $case"
        } finally { if (!$app.HasExited) { $app.Kill(); $app.WaitForExit() } }
    }
} finally { Remove-Item -LiteralPath $root -Recurse -Force }
