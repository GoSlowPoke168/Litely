# Testing

`tests\Test-OptimizePlayback.ps1` checks the prompt shown after updating from a version before 1.2.0, with a temporary Library. Exit Litely first. Use a GPU that supports direct decoding of both default originals. The script exercises an unsupported file, an update from 1.2.0 that shows no prompt, duplicate entries, Maybe later, forced lean playback, stopping conversion, optimizing two videos while paused, relaunching and skipping existing copies. It checks that both originals stay in the Library with unchanged hashes.

`tests\Run-Tests.ps1` runs the quick tests one after another and prints a pass/fail and time table; `-Full` adds the conversion and benchmark tests (`Test-BatteryCopy`, `Test-Direct`, `Test-Savings`). It stops a running Litely and starts it again afterwards.

`tests\Test-CoverThreshold.ps1` checks the "pause when covered" setting, the fade when the player closes with part of the desktop showing, and the Settings slider.

`tests\Test-Playback.ps1 "C:\path\file.mp4"` briefly renders the clip behind desktop icons, captures a frame to a temporary file, and checks paused frame identity, resume latency and loop restart. It reports process and GPU memory and frame submissions. It skips applying the captured image to Windows personalization.

`LITELY_PROBE_START_MS` sets the probe's initial seek. The default direct test checks that resuming near the end of the 10-second original skips older frames still buffered when the reader loops.

`tests\Test-Direct.ps1` converts a clip with `Litely.exe --convert` and checks the direct decoder against the lean path on it (pixels, pacing, memory, fallback). The default original has long keyframe intervals and tests switching to lean on seek. Use `-References` to generate weighted H.264 test clips with Python's `imageio_ffmpeg`. These cover padded rows, partial capture strips, reordered frames with and without a B-frame pyramid, five references without reordering and fallback at six references. The full suite includes these checks.

`tests\Test-Savings.ps1` forces the lean and legacy paths so the comparison stays consistent even when a clip supports direct decoding. It checks resource usage, frame pacing and pixel accuracy and briefly shows a video window.

`tests\Test-Stress.ps1` stops a running Litely, sends rapid pause and display-change messages, exercises the resize preview across three Library reopenings and checks for a clean exit.

`tests\Test-Visibility.ps1 "C:\path\file.mp4"` is an interactive single-monitor test. It temporarily minimizes other windows, tiles two test windows, measures the idle tray, reveals half the desktop, then restores the windows.

The tests expect the clips `hoshimi-miyabi-1080p.mp4` and `furina-in-the-void4k-1080p.mp4` in `build\wallpapers`. They are not in the repository, so pass your own clip where a script takes one.
