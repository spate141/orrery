# 03 — SD test

A minimal hardware check: mounts the microSD card (1-bit SDMMC, see
`bsp_sd.h`), writes a small file, reads it back, and confirms the bytes
round-trip. Shows PASS/FAIL on the panel and logs details over serial —
not a real experience, just a way to confirm the card and the board's SD
pins actually work before building anything that depends on storage.

## Flash it

```bash
get_idf   # or: source ~/esp/esp-idf/export.sh
cd experiences/03-sd-test
idf.py set-target esp32s3
idf.py -p /dev/ttyACM0 build flash monitor   # adjust the port for your OS
```

A FAT32-formatted card should already be inserted (see `docs/hardware.md`).
On success the panel shows "SD: PASS" and the serial log has:

```
I (xxx) sd: Name: ...
I (xxx) sd: Type: SDHC/SDXC
I (xxx) sd: Speed: ...
I (xxx) sd: Size: ...
I (xxx) sd_test: readback OK: "orrery sd read/write test"
I (xxx) sd_test: sd read/write test: PASS
```

On failure the panel shows "SD: FAIL (see log)" — check the serial log for
which step failed (mount vs. write vs. read/verify). Most common cause: the
card isn't FAT32, or isn't seated fully in the slot.
