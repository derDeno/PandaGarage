# Changelog

## 2.2.3

- Updated HW-2 to [PandaCore 0.15.0](https://components.espressif.com/components/derdeno/pandacore/versions/0.15.0). The ESP32-S3 firmware keeps the same settings, HTTP API and Home Assistant entities.

## 2.2.2

- Open **Info → Changelog** in the WebUI to read the firmware history in the PandaGarage docs.
- The README and [Sourcing Parts guide](https://derdeno.github.io/PandaGarage/getting-started/preparation/sourcing-parts/) now link directly to the [PandaGarage product page](https://dnolab.de/shop/pandagarage/).

## 2.2.1

- Tap anywhere on the dashboard update notice to open **Settings → Update**.

## 2.2.0

- Dashboard and Home Assistant update notices share the controller's GitHub check. Settings can refresh the result and display release notes. Manual uploads report the failure stage.
- WebUI sessions expire after 12 hours, logout or restart. Sign in again after upgrading. Existing HTTP API tokens remain compatible.
- Device Info includes chip, ESP-IDF, boot and memory diagnostics. Home Assistant keeps the existing entity IDs and topics.
