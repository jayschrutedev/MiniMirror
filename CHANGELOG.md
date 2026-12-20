# Changelog

## 0.9.0-beta – 2026-12

First public beta.

* OBS source "Mini Mirror (Meta Link)" for OBS Studio 33+
* Captures the Meta Link compositor image (game, Link Home, Guardian, menus, overlays) without the Oculus Mirror window
* Right / left / both eyes, or both eyes combined into a wider image (overlap and blend adjustable)
* Crop per side, "Ultra wide +/-" shaping
* Status line, "Copy diagnostics" button, optional update check (GitHub)
* Capture runs only while a source is visible; several sources share one capture
* Black-image watchdog and automatic reconnect (e.g. after switching between Link cable and Air Link), plus a Reconnect button
* Fit to screen / Stretch to screen buttons
* Detects missing Link, unsupported Link versions and different graphics cards
* 33 languages (English fallback for the rest)
* Uses the OBS 33+ plugin folder layout (not flagged as legacy)
* Own runtime loader, no Meta SDK code; GPL-2.0-or-later

