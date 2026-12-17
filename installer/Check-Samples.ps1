# Fails unless the folder holds exactly the sample files listed in samples.sha256, unchanged.
param([Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference = 'Stop'
$expected = @{}
foreach ($line in Get-Content (Join-Path $PSScriptRoot 'samples.sha256')) {
    if ($line -match '^([0-9A-Fa-f]{64})\s+(\S.*)$') { $expected[$Matches[2]] = $Matches[1].ToUpper() }
}
$found = @(Get-ChildItem $Folder -File | Where-Object { $_.Extension -in '.mp4', '.txt' })
$problems = @()
foreach ($name in $expected.Keys) {
    $file = $found | Where-Object Name -eq $name
    if (!$file) { $problems += "missing $name" }
    elseif ((Get-FileHash $file.FullName -Algorithm SHA256).Hash -ne $expected[$name]) { $problems += "changed $name" }
}
$problems += $found | Where-Object { !$expected.ContainsKey($_.Name) } | ForEach-Object { "not listed $($_.Name)" }
if ($problems) { throw "Sample videos don't match installer\samples.sha256: $($problems -join ', ')" }
"Sample videos match installer\samples.sha256 ($($expected.Count) files)."
