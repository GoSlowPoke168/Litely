<p align="center">
  <img src="assets/readme/banner.png" alt="Litely" width="720">
</p>

<p align="center"><b>Animated video wallpapers for Windows that stay light on your PC.</b></p>

<p align="center">
  <a href="../../releases/latest"><img src="https://img.shields.io/github/v/release/GoSlowPoke168/Litely?style=for-the-badge&label=Download&logo=github&logoColor=white&color=778DFC" alt="Download"></a>
  <img src="https://img.shields.io/github/downloads/GoSlowPoke168/Litely/total?style=for-the-badge&label=Downloads&color=C99AF5" alt="Total downloads">
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-6CCCFC?style=for-the-badge" alt="Windows 10 | 11">
  <img src="https://img.shields.io/badge/Size-1%20MB-F9A47E?style=for-the-badge" alt="1 MB">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0-A3E4A0?style=for-the-badge" alt="License: GPL-3.0"></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/RAM-87%25%20less-2EA043?style=for-the-badge" alt="87% less RAM">
  <img src="https://img.shields.io/badge/Video%20memory-87%25%20less-2EA043?style=for-the-badge" alt="87% less video memory">
  <img src="https://img.shields.io/badge/CPU-71%25%20less-2EA043?style=for-the-badge" alt="71% less CPU">
  <br>
  <sub>Than Lively Wallpaper, playing the same 1080p 60 fps video on two 1080p monitors. <a href="#litely-vs-lively-wallpaper">See the comparison</a></sub>
</p>

https://github.com/user-attachments/assets/5c434273-64cc-44fc-bc9d-d38bb92af4aa

Pick a video or GIF and Litely plays it behind your desktop icons, on every monitor. Your GPU does the decoding, playback stops whenever a window or game covers the desktop, and the whole app is one 1 MB program.

> [!NOTE]
> **Developer Note:** 
> Litely now updates itself! Since v1.0.2, **Update** in Settings installs each new version in one click, along with big bug fixes and optimizations.
> If you're on v1.0.1 or earlier, [download the latest version](https://github.com/GoSlowPoke168/Litely/releases/latest) once to get the updater.
>
> If you love this project, please consider giving this repo a star ⭐ to help it reach more people. 

## Litely vs Lively Wallpaper

Blossom Island, a 1080p 60 fps sample that comes with Litely, as the wallpaper on two 1080p monitors. Shorter bars are better.

<p align="center">
  <img src="assets/readme/comparison.svg" alt="Litely uses 70.6% less CPU, 86.5% less RAM and 86.6% less video memory than Lively Wallpaper" width="820">
</p>

Litely decodes the video once for all monitors and draws it straight to the desktop. Lively runs a separate player for each monitor.

<details>
<summary><b>Exact figures for four videos</b></summary>

| Video | App | CPU (one core) | RAM | Video memory |
| --- | --- | --- | --- | --- |
| Blossom Island (sample) · 1080p 60 fps | Lively Wallpaper | 17.48% | 304.35 MiB | 378.3 MiB |
|  | Litely | 5.13% $`\color{#3fb950}{\textsf{-70.6\%}}`$ | 41.1 MiB $`\color{#3fb950}{\textsf{-86.5\%}}`$ | 50.8 MiB $`\color{#3fb950}{\textsf{-86.6\%}}`$ |
|  | Litely, Lowest memory | 4.63% $`\color{#3fb950}{\textsf{-73.5\%}}`$ | 34.0 MiB $`\color{#3fb950}{\textsf{-88.8\%}}`$ | 23.9 MiB $`\color{#3fb950}{\textsf{-93.7\%}}`$ |
| Anime wallpaper · 1080p 60 fps | Lively Wallpaper | 15.38% | 327.45 MiB | 375.7 MiB |
|  | Litely | 5.45% $`\color{#3fb950}{\textsf{-64.6\%}}`$ | 36.35 MiB $`\color{#3fb950}{\textsf{-88.9\%}}`$ | 35.9 MiB $`\color{#3fb950}{\textsf{-90.4\%}}`$ |
|  | Litely, Lowest memory | 3.27% $`\color{#3fb950}{\textsf{-78.7\%}}`$ | 31.45 MiB $`\color{#3fb950}{\textsf{-90.4\%}}`$ | 23.9 MiB $`\color{#3fb950}{\textsf{-93.6\%}}`$ |
| Anime wallpaper · 1440p 60 fps | Lively Wallpaper | 20.48% | 372.2 MiB | 581.0 MiB |
|  | Litely | 4.12% $`\color{#3fb950}{\textsf{-79.9\%}}`$ | 46.35 MiB $`\color{#3fb950}{\textsf{-87.5\%}}`$ | 56.4 MiB $`\color{#3fb950}{\textsf{-90.3\%}}`$ |
|  | Litely, Lowest memory | 4.01% $`\color{#3fb950}{\textsf{-80.4\%}}`$ | 43.35 MiB $`\color{#3fb950}{\textsf{-88.4\%}}`$ | 35.2 MiB $`\color{#3fb950}{\textsf{-93.9\%}}`$ |
| Rainy Studio (sample) · 1080p 30 fps | Lively Wallpaper | 9.96% | 339.25 MiB | 375.0 MiB |
|  | Litely | 3.08% $`\color{#3fb950}{\textsf{-69.1\%}}`$ | 32.8 MiB $`\color{#3fb950}{\textsf{-90.3\%}}`$ | 50.8 MiB $`\color{#3fb950}{\textsf{-86.5\%}}`$ |
|  | Litely, Lowest memory | 2.30% $`\color{#3fb950}{\textsf{-76.9\%}}`$ | 26.1 MiB $`\color{#3fb950}{\textsf{-92.3\%}}`$ | 23.9 MiB $`\color{#3fb950}{\textsf{-93.6\%}}`$ |

Install size: Lively 396 MB, Litely 5.9 MB (the app itself is 1 MB; the rest is its uninstaller). [How this was measured](#how-this-was-measured)

</details>

## Features

<table>
  <tr>
    <td width="50%" valign="middle">
      <h3>Out of your way</h3>
      <p>Stops when a window or game covers the desktop or the PC locks, then resumes right away.</p>
      <p></p>
    </td>
    <td width="50%" valign="middle">
      <h3>Every monitor, one decoder</h3>
      <p>The video fills each monitor, cropped to fit, and is decoded only once for all of them.</p>
      <p></p>
    </td>
  </tr>
  <tr>
    <td valign="middle">
      <h3>Lowest memory mode</h3>
      <p>Converts a video once into a form Litely decodes itself, for under 25 MiB of video memory at 1080p.</p>
      <p></p>
    </td>
    <td valign="middle">
      <h3>Almost any video, or a GIF</h3>
      <p>MP4, MKV, MOV, WebM, AVI, WMV, MPEG and GIF, including HEVC, VP9 and AV1 video.</p>
      <p></p>
    </td>
  </tr>
  <tr>
    <td valign="middle">
      <h3>Pause on any frame</h3>
      <p>The paused frame becomes your Windows wallpaper, so the desktop looks the same while Litely is off.</p>
      <p></p>
    </td>
    <td valign="middle">
      <h3>Kind to your battery</h3>
      <p>Optionally plays a 30 fps copy on battery, or pauses while Windows Energy Saver is on.</p>
      <p></p>
    </td>
  </tr>
</table>

## Screenshots

<p align="center">
  <img src="assets/readme/library.png" alt="Library" width="820">
  <br><sub>The Library, with live CPU, RAM and video memory for the wallpaper</sub>
</p>

<p align="center">
  <img src="assets/readme/gallery.png" alt="Gallery view" width="820">
  <br><sub>Gallery view</sub>
</p>

## Install

1. Download **Litely-Setup.exe** from [Releases](../../releases/latest) and run it. It installs for your account only, so there's no administrator prompt.
2. Litely opens its Library. Pick a sample and select **Set wallpaper**, or select **Add video** to use your own.

From then on Litely starts with Windows and sits in the system tray. Prefer no installer? **Litely-portable.zip** runs from any folder, and **Litely-samples.zip** has the sample videos with their sources.

> [!TIP]
> Closing the Library doesn't quit Litely: your wallpaper keeps playing from the system tray. To bring the Library back, click Litely's icon in the system tray (it may be under the **^** arrow) and choose **Open Litely**, or open **Litely** from Start.

> [!NOTE]
> Litely isn't code-signed yet, so Windows may say "Windows protected your PC". Select **More info**, then **Run anyway**.

**Requirements:** Windows 10 or 11 (64-bit) and a GPU that decodes H.264 video.

## Good to know

- **Lowest memory** is chosen when you add a video. The converted copy is up to about three times larger than the original and very slightly softer in fine grain. Your original file is kept.
- **Pausing** frees the player and its video memory. When windows cover the desktop, **Smooth resume** (default) keeps the player ready for 5 minutes so the video restarts instantly, and **Maximum savings** frees it at once. Switch in **Settings** or the tray menu. **Pause when covered** in Settings sets how much of the desktop windows must cover first, from 10% to fully covered (default).
- **"Without this window"** under the Library's usage readings estimates what the wallpaper uses once the Library is closed. Litely's RAM figures match Task Manager's Memory column.
- **Only opaque windows count as covering the desktop.** Translucent windows leave the animation running.
- **Your Windows wallpaper** is set to a still from the video on every virtual desktop, so switching desktops is instant. These stills stay out of Windows' Recent images.
- **Your Library, settings and converted copies** are kept in `%LOCALAPPDATA%\Litely`. Uninstalling asks whether to delete them.
- **Updates:** once a day Litely asks GitHub for its newest version number, and nothing else. **Update** installs it in place; turn the check off in **Settings**.

## When the wallpaper is paused

Lively keeps its players loaded while paused. Litely releases its player and video memory entirely. When a window covers the desktop, Litely does the same at once with **Maximum savings**, or after 5 minutes with **Smooth resume**.

| Paused | CPU (one core) | RAM | Video memory |
| --- | --- | --- | --- |
| Lively Wallpaper | 0.22% | 278.2 MiB | 374.3 MiB |
| Litely | 0.00% | 1.7 MiB $`\color{#3fb950}{\textsf{-99.4\%}}`$ | 0.0 MiB $`\color{#3fb950}{\textsf{-100.0\%}}`$ |
| Litely, Lowest memory | 0.00% | 0.6 MiB $`\color{#3fb950}{\textsf{-99.8\%}}`$ | 0.0 MiB $`\color{#3fb950}{\textsf{-100.0\%}}`$ |

## How this was measured

- December 23–24, 2026. Litely 1.2.0 on a laptop with Intel UHD Graphics driving its panel and an RTX 4060 driving an external monitor, both set to 1920 × 1080.
- Every app was measured from outside the same way: CPU time, RAM and video memory, summed over all of each app's processes. RAM is private memory in use, as Task Manager's Memory column and Litely itself count it. Video memory is the GPU's dedicated memory, or its shared memory on a GPU where the app has none. Playing figures average two 20-second runs; paused figures are one 20-second run, read 30 seconds after pausing. CPU varied across runs, especially on the anime clips. Litely’s test visibility flag kept wallpaper playback active behind other windows.
- Lively Wallpaper 2.2.1 with default settings and hardware decoding, in its Duplicate layout, which runs one mpv player per monitor. While playing it was set to keep playing when another window had focus; it was paused with its own pause command.
- Every app played the same original files. Lowest memory played the copy Litely makes when the video is added.
- Install size leaves out the optional sample videos.
- AMD graphics are untested. If Lowest memory can't run, Litely plays the file the normal way.

## Build from source

Litely is written in C++17 against Win32, Direct3D 11 and Media Foundation.

- **App:** run `build.cmd` with the Visual Studio C++ desktop tools and the Windows SDK. It produces `build\Litely.exe`.
- **Installer and portable zip:** run `installer\build.cmd`, which also needs [Inno Setup 6](https://jrsoftware.org/isinfo.php). Sample wallpapers are bundled from `build\samples` when that folder has MP4s.

See [How Litely works](docs/how-it-works.md) and [Testing](docs/testing.md).

## Support the Project
If you find this project useful, please leave a star ⭐ on GitHub or consider supporting its development!

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/T5T725W4FX)

## License

Litely is free software under the [GNU General Public License v3](LICENSE).

Copyright © 2026 GoSlowPoke168. The bundled sample videos are from Pixabay and remain under the [Pixabay Content License](https://pixabay.com/service/license-summary/).
