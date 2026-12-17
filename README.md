<div align="center">
  <img width="150" src="https://derDeno.github.io/PandaGarage/img/logo.png" />
</div>

# PandaGarage - A Hörmann Garage Door Controller

![GitHub Release](https://img.shields.io/github/v/release/derDeno/PandaGarage?display_name=release&style=for-the-badge&color=blueviolet)
![Build](https://img.shields.io/github/actions/workflow/status/derDeno/PandaGarage/release.yml?branch=main&label=Build%20Status&style=for-the-badge)
[![license](https://img.shields.io/badge/license-Noncommercial-blue?style=for-the-badge)](LICENSE)
![GitHub Issues or Pull Requests](https://img.shields.io/github/issues/derDeno/PandaGarage?style=for-the-badge)


Key Features of the PandaGarage Controller:
- Wireless garage door control via Wi-Fi
- Web-based user interface (WebUI) with support for 6 languages
- Intuitive and comprehensive settings pages
- Native integration with Home Assistant via MQTT
- Well-documented API for custom integrations
- Optional secure access for both API and WebUI
- Over-the-air (OTA) firmware updates
- Access log to track who operated the garage door and when
- Optional sound notifications for door opening and closing
- Built-in sensors for temperature, humidity, and ambient light


## Moving to PandaGarage 2.0

**Updating HW-2 from 1.x?** Install the filesystem (WebUI) first, then the
firmware from the same release. HW-1 stays on its legacy release.
Read the [2.0 migration guide](https://derdeno.github.io/PandaGarage/migration-2-0)
for custom integrations, existing forks and update instructions.

## PandaHCP Core

The DIY community helped get PandaGarage started. The application, WebUI
and integrations remain available as source. We distribute the controller
as a [precompiled ESP32-S3 library](lib/PandaHCP/README.md) to protect the
work behind the protocol implementation. Compatible DIY boards get the
same Core features offline, without an account, activation or board lock.

You can build your own noncommercial firmware. When sharing it, include
the [Core license](lib/PandaHCP/LICENSE) and the credit below. If you use
PandaGarage code too, keep the [application notices](LICENSE) as well.
Selling boards with the Core installed or offering a paid integration
requires a separate written agreement.

PandaHCP Core by DNO Labs — https://github.com/derDeno/PandaGarage

## Getting Started
For comprehensive information on getting started and the features supported by this project, please refer to the documentation:

[Documentation found here](https://derdeno.github.io/PandaGarage/)

## Firmware releases

Build firmware and filesystem images for **HW-2 only**. HW-1 is legacy code and no longer receives new builds. Use `pio run -e HW-2` for the firmware and `pio run -e HW-2 -t buildfs` for the filesystem.

Merging a pull request from this repository's `dev` branch into `main` creates a draft release. Maintainers can also select **Actions → Firmware release → Run workflow**, choose `main` and enter the exact firmware version, such as `2.0.0`. Both paths use `VERSION` in `src/config.h` for the tag and `data/version.txt` for the WebUI. Existing tags and drafts are left untouched. Review the files and checksums before publishing the draft.

- For OTA updates, select `PandaGarage-HW-2-firmware-<version>.bin` for the firmware and `PandaGarage-HW-2-filesystem-<version>.bin` for the WebUI.
- For a fresh installation, flash `PandaGarage-HW-2-full-<version>.bin` at offset `0x0`. This 8 MiB image overwrites the entire flash, including saved settings.

Release downloads include the application and Core licenses and the
PlatformIO dependency notices. `LGPL-SOURCES.zip` provides library sources.
Use the matching release tag for the application and linkable Core archive.
To generate the notices and library sources after a clean HW-2 build
on Ubuntu, run `python release_notices.py release-assets`. On other systems
use `--gpl3` and `--lgpl21` to supply the GNU license texts.

## WebUI development

Edit the UTF-8 files in `data/`. Each page shares `assets/js/app.js` and `assets/css/ui.css`. The dashboard uses `/api/events` for live changes and `/api/status` for snapshots. Language files live in `assets/js/i18n/`.

Run `pio run -e HW-2 -t buildfs` from this directory. PlatformIO runs `pack_ui.py` to prepare a compressed copy in `.pio/build/HW-2/webui/`. ESPAsyncWebServer serves these files at their original URLs. The build prints the total file payload. The size of `littlefs.bin` always matches the partition size.

Run `node test/webui.cjs` with Playwright and its Chromium browser installed to test the UI against a local mock device. Set `PG_WEBROOT` to the prepared directory to test gzip delivery. Set `PG_SHOTS` to a directory to save previews and the sample diagnostic ZIP. Node is only needed for browser tests.


## Where to buy?
If you prefer a pre-assembled PCB with pre-installed firmware, ready to run in under a minute, visit my store here:

[PandaGarage PCB](https://vumado.de)

PandaGarage Controller PCB Features:
- Custom-designed, all-in-one PCB – no externally soldered low-cost modules
- Integrated sensors for temperature, humidity, and ambient light
- Built-in piezo buzzer for audible notifications
- I²C header for connecting additional sensors (some supported natively by the firmware)


## Project supporters
This project is currently supported by the following contributors/sponsors:

**JLCPCB / EasyEDA**

![](https://derDeno.github.io/PandaGarage/img/sponsor_easyeda.png)
![](https://derDeno.github.io/PandaGarage/img/sponsor_jlcpcb.png)


If you're interested in supporting this project, you can:

- Reach out on Discord [here](https://discord.gg/8VhnsCXKun).
- Contribute to the codebase on [GitHub](https://github.com/derDeno/PandaGarage/blob/HEAD/CONTRIBUTING.md#pull-requests).

Your contributions and support are greatly appreciated!

