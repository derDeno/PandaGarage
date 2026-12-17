# PandaHCP Core for ESP32-S3

Compatible DIY boards and PandaGarage HW-2 get the same controls and
diagnostics offline without activation. See [LICENSE](LICENSE) for the
noncommercial terms and required credit when sharing a project.

### Sharing your project

Keep [LICENSE](LICENSE) with your download, including the ArduinoJson notice.
Copy this line into your README, documentation or credits screen.

> PandaHCP Core by DNO Labs — https://github.com/derDeno/PandaGarage

Your own code can keep its own license. If you also use the PandaGarage
application or WebUI, follow its [separate terms](https://github.com/derDeno/PandaGarage/blob/main/LICENSE). For paid
integrations or boards sold with the Core, arrange written permission with
[DNO Labs](https://github.com/derDeno/PandaGarage/issues) first.

## PlatformIO

Copy this entire directory to `lib/PandaHCP`. Use the Arduino framework,
`platformio/espressif32@7.1.3` and `bblanchon/ArduinoJson@7.4.3` with its
default configuration. The binary targets the ESP32-S3 and the C++ ABI
of this toolchain. Reserve UART2 and allow the task to run on core 1.

The [status example](examples/status/main.cpp) prints fresh positions.
Set the GPIOs for your RS485 transceiver before calling `begin`. Defaults
match HW-2. Use address 2 for the legacy profile or set `gateway` and
address 42 together.

## Application interface

All functions are in [PandaHCP.h](src/PandaHCP.h). Use one controller.

* Call `begin(config)` once. Success means the task started. Check
  `statusFresh()` before using position or light data. Call `poll()`
  frequently from the application loop for scheduled reads and logging.
* `state()` returns a copy. Positions range from 0 (closed) to 1 (open).
  One consumer can use `state(true)` to clear the change indicator.
* `openDoor()`, `closeDoor()`, `stopDoor()`, `toggleDoor()`,
  `halfPositionDoor()`, `ventilationPositionDoor()`, `setPosition(percent)`,
  `turnLight(on)` and `toggleLight()` report whether the request was accepted
  or already satisfied. Check fresh state for completion. Never retry motion
  automatically after a rejected command.
* `requestIdentity()`, `requestStatistics()`, `requestClock()` and
  `requestFaults()` queue asynchronous reads on supported drives. Use
  `driveModel()`, `driveHint()`, `driveStatistics()` and `lastFault()`
  for snapshots. A zero `receivedAt` means no complete reading yet.
  `diagnostics(out, true)` includes private information such as the drive
  serial number, clock and fault history. Restrict it to authorized users.
* Call `preparePause()` before an update, `cancelPause()` after cancellation,
  and `stopForRestart()` only immediately before restarting.
* Optional callbacks and the NVS namespace must remain valid for the
  controller's lifetime. Leave `cacheNamespace` unset to disable persistence.
  The `updating` callback runs inside critical sections. It must only read
  an atomic flag. Never block or call back into the library from it.
