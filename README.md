<p align="center"><img src="assets/icon.png" width="128" height="128" alt="Mini Mirror icon"></p>

<h1 align="center">Mini Mirror</h1>

**Free open-source beta** · OBS plugin that brings your **Meta Quest Link** image directly into OBS, without opening Oculus Mirror.

Mini Mirror takes the finished image from the Meta Link compositor straight into OBS: game, Link Home, Guardian, Meta menus and overlays. It does not need the *Oculus Mirror* window, so there is nothing to keep open or out of the way, and it costs less GPU time.

## Requirements

- Windows 10/11, 64-bit
- **OBS Studio 33 or newer** (64-bit)
- **Meta Horizon Link** – cable or Air Link
- OBS and Meta Link must run on the **same graphics card**

Not supported: Virtual Desktop, Steam Link, ALVR (they don't use the Meta Link compositor).

## Install

1. Download `MiniMirror-<version>-win64.zip` from [Releases](https://github.com/jayschrutedev/MiniMirror/releases).
2. Close OBS, unzip, run `install.bat`.
3. In OBS: **Sources → + → Mini Mirror (Meta Link)**.

Uninstall: close OBS and run `uninstall.bat`.

Windows SmartScreen or your antivirus may warn because the DLL is not code-signed. The full source is in this repository, so you can build it yourself.

## Settings

| Group | Setting | What it does |
|---|---|---|
| Mini Mirror (bottom) | Status line, *Refresh status*, *Reconnect*, *Copy diagnostics* | Shows whether Link is connected. *Copy diagnostics* puts details on the clipboard for bug reports. |
| Capture | Width / Height | Capture resolution. 1280×720 (default) is the cheapest; higher resolutions cost a little compositor time. |
| | Eye | Right, left, both side by side, or **both combined** (a wider image stitched from both eyes). |
| | Undistorted / Guardian / Notifications / Menus | Which layers are included. |
| Crop | Left / Right / Top / Bottom | Cuts away the edges (0–45 %). |
| | Fit to screen / Stretch to screen | Sets the source to fill the canvas in every scene it is in (like Ctrl+F / Ctrl+S). It stays filled when you change the crop later. |
| Image shape | Ultra wide +/- | Stretches or compresses the image towards the sides. |
| | Overlap / Blend width | Only for *both combined*: how much the eyes overlap and how soft the seam is. |
| Mini Mirror (bottom) | Check for updates | Asks GitHub once per OBS start whether a newer version exists. |

Capture runs only while a Mini Mirror source is visible. If you use several Mini Mirror sources, they share one capture; the first visible source decides the capture settings, while crop and shape are per source.

## Known limits

- Mini Mirror uses **internal, undocumented** Meta Link functions (the same ones the Oculus Mirror tool uses). A Meta update can break it at any time. The status will then say *not supported*. Check for a Mini Mirror update in that case.
- *Both combined* shows ghosting on objects close to your face (the two eyes see them from different angles). Keep the blend width small.
- This is a beta. Please report problems (see below).

## Privacy

The update check sends one anonymous HTTPS request to `api.github.com` when OBS starts (only if *Check for updates* is on). Nothing else leaves your PC. No telemetry.

## Bugs and ideas

Open an [issue](https://github.com/jayschrutedev/MiniMirror/issues/new/choose). For bugs, click **Copy diagnostics** in the source settings and paste the result into the issue.

## Troubleshooting

- **"Meta Horizon Link not found"** – install the Meta Horizon Link PC app.
- **"Waiting for Meta Link"** – start Link in the headset. Mini Mirror connects automatically.
- **"Waiting for an image"** – the headset is probably asleep. Put it on.
- **"Different graphics cards"** – on laptops, set OBS to the dedicated GPU (Windows Settings → Display → Graphics).
- **Black image after switching between cable and Air Link** – Mini Mirror notices a black image and reconnects by itself after a few seconds. You can also click **Reconnect**.
- **Black image after a Meta update** – check Releases for a new Mini Mirror version.

## License

GPL-2.0-or-later, see [LICENSE](LICENSE). © 2026 Jay Schrute.

Mini Mirror is not affiliated with, endorsed by or supported by Meta Platforms. "Meta", "Quest" and "Oculus" are trademarks of Meta Platforms, Inc. OBS Studio is a trademark of its respective owners.

