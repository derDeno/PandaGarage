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

**Moving from the old HW-2 layout?** Save your settings first. The new
ESP-IDF layout requires a full USB installation and erases settings and logs.
Future OTA updates use a single firmware file with the WebUI included.
HW-1 stays on its legacy release.
Read the [2.0 migration guide](https://derdeno.github.io/PandaGarage/migration-2-0)
for custom integrations, existing forks and update instructions.

## PandaHCP Core

The DIY community helped get PandaGarage started. The application, WebUI
and integrations remain available as source. We distribute the controller
as a [precompiled ESP32-S3 library](lib/PandaHCP/src/PandaHCP.h) to protect the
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

On PandaGarage 2.2.0 and later, **Settings → Update → Firmware Update** compares the
installed version with the latest stable GitHub release. Select **Update** or
**Reinstall** to review the release notes. Wait until the door is stationary
and confirm in the dialog to start installation. The same online installer is
available under **GitHub firmware** on 2.1.2.
To upgrade from native firmware 2.1.0 or 2.1.1, upload the OTA file manually once.

For a manual installation, choose **one** file for your HW-2 board from the [release downloads](https://github.com/derDeno/PandaGarage/releases).

| Situation | File | How to install |
| --- | --- | --- |
| First installation or migration from the old layout | `pandagarage-v<version>-full.bin` | [Full USB installation](https://derdeno.github.io/PandaGarage/getting-started/preparation/installation/) at offset `0x0`. This replaces the partition table and all device data. |
| Update on the new layout | `pandagarage-v<version>-ota.bin` | Open **Settings → Update → Firmware (.bin)** and upload this file. |

The firmware includes the WebUI, setup wizard and translations. The two
3520 KiB OTA slots each hold a complete application. The 1 MiB LittleFS
partition stores logs only. A successful rollback restores the previous
application and UI together.

## Changes in 2.2.1

- Tap anywhere on the dashboard update notice to open **Settings → Update**.

## Changes in 2.2.0

- Dashboard and Home Assistant update notices share the controller's GitHub check. Settings can refresh the result and display release notes. Manual uploads report the failure stage.
- WebUI sessions expire after 12 hours, logout or restart. Sign in again after upgrading. Existing HTTP API tokens remain compatible.
- Device Info includes chip, ESP-IDF, boot and memory diagnostics. Home Assistant keeps the existing entity IDs and topics.

## Building the standalone project

Use PlatformIO Core 6.2.0 with Git and Python 3.12. Install esptool 4.7.0
for packaging. From the project root, run the following in a clean checkout.

```sh
pio run -e HW-2-IDF
python release.py
```

The build links `prebuilt/libPandaHCP.a`. The packaging script checks the
application, embedded assets and 8 MiB layout, then creates `release-assets/`
with the OTA and USB images, licenses, third-party notices and SHA-256 checksums.

Merging a pull request from this repository's `dev` into `main` creates
a release draft for `PROJECT_VER` from `CMakeLists.txt` if that version is new.
Maintainers can also run **Actions → HW-2 embedded firmware → Run workflow**
on `main` with that exact version. Review the draft and checksums before publishing.

## WebUI development

Edit the UTF-8 files in `data/`. Each page shares `assets/js/app.js` and `assets/css/ui.css`. The dashboard uses `/api/events` for live changes and `/api/status` for snapshots. Language files live in `assets/js/i18n/`.

Run `pio run -e HW-2-IDF` after editing the UI. The build stages the files
with `embed_ui.py` and packs them into the application with PandaCore.
The firmware serves these files at their original URLs.

Run `node test/webui.cjs` with Playwright and its Chromium browser installed to test the UI against a local mock device. Set `PG_SHOTS` to a directory to save previews and the sample diagnostic ZIP. Build once before running the browser checks so that the shared PandaCore scripts and OTA stylesheet are available. Node is only needed for browser tests.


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

