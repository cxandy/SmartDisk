# Smart Disk firmware — source provenance

This directory is a development copy of **AI Wireless Disk v1.9.0**, used as the
starting point for the Smart Disk firmware (GPL-compatible reuse path chosen on
2026-12-12).

- Upstream source: OSHWHub `course-examples/project_usumltdc`
  (UUID `aed9529d6afe4b209d7758a425b18051`)
- Downloaded package: `audit/ai-wireless-disk/ESP32-Wireless-Disk-R2.zip`
  - outer SHA-256: `b6bcdf617d32db2757a504cd9947f6e28119ea0316c73ef08a6b09f71dcf41e5`
  - inner `源码/wireless-disk.zip` SHA-256:
    `a274baa7f44e785d83a256f73519ab416e81917a5c7722b9eb017531e7f480bb`
- Copy root: `firmware/smartdisk`

**License status:** the OSHWHub page declares GPL 3.0, but the downloaded
package has no top-level `LICENSE`, no `THIRD_PARTY_NOTICES.md`, and no
`SOURCE_SHA256SUMS.txt`; its README says it did not redefine the application
source license. A written clarification request has been submitted to the
author. Until that is answered, this directory is a private development copy,
not a redistributable release. Do not publish binaries or source from it yet.

Component licenses retained from the upstream package:

- `components/esp_tinyusb/LICENSE` — Apache-2.0
- `components/tinyusb/LICENSE` — MIT
- `components/fatfs/ESP-IDF-LICENSE` — Apache-2.0
- `vendor/libsmb2/COPYING` — LGPL-2.1+ for the library
- `assets/fonts/` — OFL notices retained
- `main/qrcodegen.c`, `main/qrcodegen.h` — MIT, Project Nayuki
  (https://www.nayuki.io/page/qr-code-generator-library); vendored unchanged
  except for line-ending normalization.

Local changes should be recorded in this file or in a `CHANGELOG` before
release.

## Local changes (2026-12-12, Smart Disk prototype)

- `main/storage.c`: USB composite changed from CDC + MSC to **MSC + NCM**.
  ESP32-S3 cannot fit CDC + NCM + MSC (five non-zero endpoints are already used
  by MSC+NCM). CDC diagnostics console removed from this configuration.
- `main/storage.c`: device descriptor now uses product ID `0x4010` (prototype,
  Espressif VID). Change to the product's own VID/PID before release.
- `main/usb_net.c`, `main/usb_net.h`: USB NCM bridged to an lwIP Ethernet netif
  at `192.168.7.1/24` with a DHCP server, based on the ESP-IDF `sta2eth`
  example (Unlicense OR CC0-1.0).
- `main/storage.c`: seed NCM MAC string descriptor before TinyUSB install so
  early enumeration never sees an empty MAC.
- `main/CMakeLists.txt`: add `usb_net.c`.
- `sdkconfig` / `sdkconfig.defaults`: enable NCM, disable CDC, disable the UART0
  console and bootloader log (IO43 is SD_CLK since the 2026-12-12 wiring).
- `main/web.c`: downloads now use FatFs `FIL` with 64-bit `f_size`/`f_lseek`
  and support single `Range: bytes=` requests (206/416, `Accept-Ranges`,
  `ETag`, `If-Range`). This bypasses the 32-bit VFS `off_t` so files above
  4 GiB can be streamed. Directory listings also use `f_opendir`/`f_readdir`
  so exFAT sizes keep all 64 bits. Uploads remain VFS-based and are still
  capped by the 32-bit HTTP request length (4 GiB - 1 byte).
- `main/reader.h`, `main/storage.c`: add `storage_fatfs_drive()` so the Web
  layer can build FatFs paths while holding a storage lease.
- `main/smb_server.c`: remove the artificial 1 MiB SMB write/EOF cap; the
  backend now accepts offsets and lengths up to `INT32_MAX` (32-bit VFS
  limit). Add share-root subdirectory support: component-wise UTF-8 path
  mapping with `..`/drive-letter/invalid-FAT rejection, directory create and
  open, child listing below any directory handle, and empty-directory
  delete-on-close. Files above ~2 GiB are still not supported by SMB.
- `docs/hardware-audit.md`: rewritten to apply the 2026-10-29 wiring
  revision (`LCD_RST=3`, `MODE_KEY=18`, GPIO46 must stay low at reset) and
  to record the unresolved `N8R8` 8 MiB vs 16 MiB flash configuration.
  The pristine `audit/` copy of the upstream package is unchanged.
- `docs/prototype-bringup.md`: new build/flash/enumeration/A+ switch test
  plan for the private prototype, covering Windows 11, Linux and macOS.
  These steps are planned, not executed.
- `tests/check_usb_descriptor.py`: new static check of the linked MSC+NCM
  descriptors (device `303A:4010`, 0x75-byte config, 3 interfaces, NCM
  functional descriptors, MAC string index 6, seed-before-install order).
  It only inspects the built image; it does not prove host enumeration.
- Build verified with ESP-IDF 5.5.1 (upstream pins 5.5.5) for `esp32s3`;
  **not** flashed or host-tested yet.

## Local changes (2026-12-13, Smart Disk v1.10.0)

- `main/display.c`, `main/dashboard.c`, `main/buttons.c`: 128×64 SH1106 I2C OLED
  on SCL=11/SDA=21 with an 8-page row UI; buttons LEFT=42, CENTER=40,
  RIGHT=39 (OLED/button pin revision in `hardware/`).
- `main/dns_portal.c` (new), `main/network.c`: captive-portal DNS on UDP/53
  while the device hotspot is up; only A queries are answered, with the AP
  address. Started/stopped with the AP, so router (STA) mode is untouched.
- `main/web.c`: captive-portal probe routes (`/generate_204`,
  `/hotspot-detect.html`, `/connecttest.txt`, `/ncsi.txt`, `/redirect`, and a
  GET wildcard) that redirect to the device page only while the AP is active.
- `main/network.c`, `main/web.c`: `GET /api/wifi/scan` lists nearby 2.4 GHz
  networks; `POST /api/wifi` test-connects for up to 20 s in APSTA mode and
  only saves on success, otherwise restoring the previous configuration.
- `main/dashboard.c`, `main/qrcodegen.c/h` (new): the OLED network page shows
  a scannable QR code for `http://<device-ip>/` when the station is connected.
- `main/reader.h`: version 1.10.0; network status carries the last test result.
- `web/index.html`, `tests/test_web_ui.cjs`: Wi-Fi scan list and test-connect
  UX with the result shown once after reconnecting.
- `docs/user-manual-zh.md`: usage-first Chinese manual updated for the above.

These changes remain subject to the license clarification above. No release
artifacts should be published until it is resolved.
