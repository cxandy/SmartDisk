# Wireless TF local patch

Base: Espressif esp_tinyusb **2.3.0**, repository commit
`0a1e5fd0f7f9d3c58a0d4949b5d1bfbf23af8d96`, extracted from the installed
component archive. Original Apache-2.0 LICENSE and source copyright notices remain.
This is a project-owned fork; do not replace it with an unpatched managed component.

The reader sets `auto_mount_off=1`. USB attach/reset/detach never transfers SD
ownership. MSC and CDC remain configured together, including during WiFi mode.

Changes in `tinyusb_msc.c` / `tinyusb_msc.h`:

- New host admission gate and in-flight count, guarded by the existing critical
  section. Fresh media defaults to closed. READ10 and synchronous WRITE10
  hold an in-flight reference until media completion. Closing the gate does not
  discard already accepted writes. The upstream deferred-write buffer was removed:
  WRITE10 returns success only after SDMMC completes; errors return failed SCSI
  status immediately instead of merely logging after a successful CSW.
- SCSI START STOP UNIT eject only succeeds after all accepted I/O completes. It
  closes the gate and emits `EJECT_REQUEST`; the application storage worker performs
  the mount. Unsolicited load/start does not reclaim the application's card.
  A clean eject received while the application has already closed admission is
  still reported. The callback publishes consent before the storage task resumes;
  a failed medium never acknowledges successful safe eject.
- TUR and capacity are snapshots under the same critical section. Raw I/O is
  guarded independently of TUR. I/O failure closes the gate and emits `IO_ERROR`.
- SYNCHRONIZE CACHE acknowledges only a clean, drained medium. Eject with pending
  I/O fails for host retry; no timeout is interpreted as a successful flush.
- Mount/unmount return real errors. FAT ownership changes only after successful
  mounting. `do_not_format=true` returns an unsupported-filesystem error; no format.
- Deleting media atomically retires its guard while checking the closed gate and
  zero I/O references. Retiring media disappears from LUN lookup before unmount,
  preventing a concurrent eject callback from pinning the object in the check/free
  window. Failed unmount cancels retirement and leaves the gate closed. Failed creation
  removes its LUN mapping before freeing the object.
- SDMMC block backing rejects non-sector-aligned/out-of-range commands rather
  than silently ignoring an offset.
- Successful READ10/WRITE10 payload bytes are counted under the MSC critical
  section and exposed through `tinyusb_msc_get_traffic()` for USB throughput
  display. Failed commands are not counted; these values are payload bytes,
  not USB line rate.

`tests/test_storage_guard.py` compiles and executes the production gate helper.
Board qualification is still required: write-in-progress/eject, repeated USB reset while
WiFi has open files, interrupted upload, card removal, SD fault, no-card CDC,
unsupported exFAT mount without formatting, suspend/resume and OTA exclusion.

The board has no card-detect input. WiFi I/O failures close admission and require
an explicit safe rescan. A USB-exposed medium with a sticky SD fault stays owned by
USB; power off before reinserting the card because successful flush/eject can no
longer be established. Removing a mounted card is not made safe by firmware.
