## Moving to PandaGarage 2.0

Thanks to everyone who built a board, tried a different drive or shared
feedback. Your work helped PandaGarage get started.

The application, WebUI and integrations remain available as source. The
controller now ships as **PandaHCP Core**, a precompiled ESP32-S3 library.
This lets us share the features with DIY builders while protecting the
work behind the protocol implementation. Compatible DIY hardware gets
the same Core features offline, without registration or activation.

### Updating from 1.x

- **HW-2 only.** HW-1 stays on its legacy firmware. A version marked
  **Pre-release** is for testing.
- In **Settings → Update**, install this release's **filesystem** first.
  After the restart, install its **firmware**. Check both versions under
  **Info → Device Info**. The **full** image overwrites settings and is
  for a fresh installation only.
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
The matching source tag and **LGPL-SOURCES.zip** provide the application,
linkable Core archive and LGPL library sources. See the notices for rebuild
instructions. Commercial use of the Core requires a separate written agreement.

PandaHCP Core by DNO Labs — https://github.com/derDeno/PandaGarage

[Migration guide and FAQ](https://derdeno.github.io/PandaGarage/migration-2-0)
· [Report an issue](https://github.com/derDeno/PandaGarage/issues)
