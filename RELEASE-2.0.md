## Moving to PandaGarage 2.0

Thanks to everyone who built a board, tried a different drive or shared
feedback. Your work helped PandaGarage get started.

The application, WebUI and integrations remain available as source. The
controller now ships as **PandaHCP Core**, a precompiled ESP32-S3 library.
This lets us share the features with DIY builders while protecting the
work behind the protocol implementation. Compatible DIY hardware gets
the same Core features offline, without registration or activation.

### Installing on HW-2

PandaGarage 2.0 uses ESP-IDF and embeds the WebUI in the firmware.
HW-1 stays on its legacy firmware. Choose **one** image for HW-2.

- **New board or previous layout, including 1.x.** Save your settings and
  disconnect RJ12. A full USB installation with
  `PandaGarage-HW-2-full-2.0.0.bin` at offset `0x0` replaces the partition
  table and erases settings, credentials and logs. Configure the board again.
- **Already on the embedded layout.** Use **Settings → Update → Firmware (.bin)**
  to upload `PandaGarage-HW-2-firmware-2.0.0.bin` once. The WebUI updates
  with the application. Check the firmware version under **Info**.

### For developers

- Custom diagnostics clients should read `actuatorHint` and
  `identity.events[].kind` (`serial` or `firmware`). Raw flags and
  numeric transfer details are no longer returned.
- The 2.0 repository starts with a fresh history. Keep older checkouts
  and reapply your changes in a fresh clone. Earlier versions keep the
  terms supplied with them.

### Reusing the Core

You can link the Core into your own noncommercial firmware. When sharing,
include **PandaHCP-LICENSE.txt** and the credit below. For PandaGarage
builds also keep **PandaGarage-LICENSE.txt** and **THIRD-PARTY-NOTICES.txt**.
The matching source tag contains the application and linkable ESP-IDF
Core archive. See the README for build instructions. Commercial use of the Core requires a separate written agreement.

PandaHCP Core by DNO Labs — https://github.com/derDeno/PandaGarage

[Migration guide and FAQ](https://derdeno.github.io/PandaGarage/migration-2-0)
· [Report an issue](https://github.com/derDeno/PandaGarage/issues)
