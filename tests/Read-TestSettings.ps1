# Windows briefly locks the INI while saving playback or slider changes.
function Read-TestSettings([string]$Path) {
    for ($attempt = 0; ; $attempt++) {
        try {
            return [IO.File]::ReadAllLines($Path)
        } catch [IO.IOException] {
            if ($attempt -ge 10 -or ($_.Exception.HResult -band 0xffff) -notin 32,33) { throw }
            Start-Sleep -Milliseconds 20
        }
    }
}
