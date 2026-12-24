# Runs the quick tests (or every test with -Full), one PowerShell each, and prints a pass/fail and time table.
# Stops a running Litely first and starts it again afterwards.
param([switch]$Full, [string]$Clip = (Join-Path $PSScriptRoot '..\build\wallpapers\hoshimi-miyabi-1080p.mp4'))
$clip = (Get-Item -LiteralPath $Clip).FullName
$tests = [ordered]@{ 'Test-CoverThreshold' = @(); 'Test-Visibility' = @($clip); 'Test-Stress' = @(); 'Test-BatterySwitch' = @(); 'Test-Playback' = @($clip) }
# Benchmarks and conversions: slower, for before a release.
if ($Full) { $tests += [ordered]@{ 'Test-BatteryCopy' = @(); 'Test-Direct' = @('-References'); 'Test-Savings' = @() } }
$running = @(Get-Process Litely -ErrorAction SilentlyContinue | % Path | Sort-Object -Unique)
Get-Process Litely -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
$host_ = (Get-Process -Id $PID).Path
$rows = @()
try {
  foreach ($name in $tests.Keys) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $log = Join-Path ([IO.Path]::GetTempPath()) "Litely-$name.log"
    $testArgs = $tests[$name]
    & $host_ -NoProfile -File (Join-Path $PSScriptRoot "$name.ps1") @testArgs *> $log
    $code = $LASTEXITCODE
    Get-Process Litely -ErrorAction SilentlyContinue | Stop-Process -Force
    $rows += [pscustomobject]@{ test = $name; result = $(if ($code) { 'FAIL' } else { 'pass' }); seconds = [int]$watch.Elapsed.TotalSeconds; log = $log }
    $rows[-1] | Format-Table -HideTableHeaders | Out-String | % Trim
  }
} finally {
  foreach ($path in $running) { Start-Process $path '--startup' }
}
$rows | Format-Table -AutoSize | Out-String -Width 200
if ($rows | ? result -eq 'FAIL') { exit 1 }
