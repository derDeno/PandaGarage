# Contributing to PandaGarage

The application, WebUI and integrations are available for noncommercial
development. [PandaHCP](lib/PandaHCP/README.md) provides the controller
interface and a minimal ESP32-S3 example. See the [license overview](LICENSE)
for redistribution and attribution.

## Pull requests

Start from the current `dev` branch. If you have an older checkout from
before the 2.0 migration, clone the repository into a fresh directory and
reapply only your own changes. Keep your old checkout for reference.
Open your pull request against `dev`.

Build both images from the project root using PlatformIO.

```sh
pio run -e HW-2
pio run -e HW-2 -t buildfs
```

For WebUI changes, run `node test/webui.cjs` with Playwright and Chromium
installed. This test uses a mock controller. Include the hardware revision,
firmware and WebUI versions and the checks you ran in your pull request.

## Reporting issues

Describe the behavior, the steps to reproduce it and which drive you use.
Remove serial numbers, network details and credentials from screenshots or
logs before posting. Keep raw bus recordings and device backups private.
For controller problems, include the connection state and error counters
from **Info → Expert mode**.
