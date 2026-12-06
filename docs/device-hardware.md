# Physical device inventory

The units Ryan plans to bring onsite, what is known about each, and the measurements made on them.
Vendor specifications describe the product, not a particular unit. Hardware behaviour that drivers
depend on lives in [devices-esp32.md](devices-esp32.md) and [devices-cardputer.md](devices-cardputer.md).

## Fleet

| Slots | Count | Product | Status |
|---|---:|---|---|
| CP-01 to CP-03 | 3 | [M5Stack Cardputer-Adv, K132-ADV](https://shop.m5stack.com/products/m5stack-cardputer-adv-version-esp32-s3) | Three units identified and flashed. |
| ESP-01 to ESP-03 | 3 | [Waveshare ESP32-S3-Touch-AMOLED-1.8](https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm) | Three units identified and flashed. |

The slot names are proposals. No unit is physically labelled yet.

## Identified units

Every unit enumerates as USB ID `303a:1001` (Espressif USB JTAG/serial), which does not say which
board it is. The USB serial matches the chip MAC, and port names change on replug, so `device.ts
flash` checks the MAC before writing (`--expect-mac`).

| MAC suffix | Board | Flash, PSRAM | Last flashed | Notes |
|---|---|---|---|---|
| `76:2e:80` | Cardputer ADV | 8 MB, none | 2026-12-05, `main` c579601, app only | Saved Wi-Fi kept. Rejoined its network and set the clock on boot. |
| `77:21:00` | Cardputer ADV | 8 MB, none | 2026-12-05, `main` c579601, full image | First seen this day; the full flash replaced whatever it shipped with. Boot found the IMU, 287 KB heap free (largest block 263 KB). No Wi-Fi saved, so it starts offline. |
| `e0:ea:24` | Cardputer ADV | 8 MB, none | 2026-12-05, `main` c579601, full image | First seen this day; the full flash replaced whatever it shipped with. Boot found the IMU, 287 KB heap free (largest block 263 KB). No Wi-Fi saved, so it starts offline. |
| `3a:d3:f0` | Waveshare AMOLED V2 | 16 MB, 8 MB | 2026-09-25, `cc93461`, app only | Runs an older build. Has no Wi-Fi saved. |
| `3b:7c:c4` | Waveshare AMOLED | 16 MB, 8 MB | 2026-12-05, `main` c579601, app only (full image 2026-12-04) | Previously ran other firmware, probably Waveshare's demo. The full flash erased it, so no Wi-Fi is saved. Boot found the panel, the QMI8658 at `0x6B` and the ES8311 at `0x18`; LVGL pool 12% used of 257,468 bytes. Reading its flash back over serial failed twice; writing and verifying worked. |
| `8d:4d:5c` | Waveshare AMOLED | 16 MB, 8 MB | 2026-12-05, `main` c579601, full image | First seen this day; the full flash replaced whatever it shipped with. Boot found the CO5300 panel, the QMI8658 at `0x6B` and the ES8311 at `0x18`; LVGL pool 12% used of 257,376 bytes, 191,580 bytes internal heap free. No Wi-Fi saved, so it starts offline. Revision label not checked. |

The December builds have no API key, so views that need one show "no key". The September builds
carried a private read-only demo key injected through a temporary header; no keyed image or
credential is published.

## Vendor specifications

The Cardputer-Adv page lists an ESP32-S3FN8 with 8 MB flash, a 240x135 ST7789V2 TFT, a 56-key
keyboard, a BMI270 IMU and a 1750 mAh battery. The 1400 mAh plus 120 mAh battery belongs to the
older Cardputer and v1.1.

The V2 Waveshare board has an ESP32-S3R8, 8 MB PSRAM, 16 MB flash, a 368x448 AMOLED on a CO5300,
CST820 touch, a QMI8658 IMU and an AXP2101 PMIC. The battery (3.7 V, MX1.25) is an order option.
The label on the back gives the revision, so V2 is confirmed only for `3a:d3:f0`.

## Measurements

The idle soak on 2026-09-23 ran `3a:d3:f0` for 7 h 22 min with 441 identical health lines: 158,024
bytes of internal heap free, a low of 149,108, 67,512 bytes free in the LVGL pool. Idle firmware
neither leaks nor fragments. It had no Wi-Fi saved, so memory under network load and TLS is still
unmeasured.

Battery: the ESP32 read 3% and charging after a night unplugged, and 74% after a short unplug. No
runtime figure exists for either board.

Touch lag before and after the September fix is in
[devices-esp32.md](devices-esp32.md#touch-lag-measured-2026-09-25).

### Audio check, 2026-09-25

The `platform/esp32/tools/audio` sketch on `3a:d3:f0`. The ES8311 answered as `0x83 0x11`.

| Cycle | Quiet RMS | Tone RMS | 1 kHz rise | Talk peak |
|---|---|---|---|---|
| 1 | 42 | 29,686 | 100.3 dB | 199 |
| 2 | 43 | 29,667 | 103.2 dB | 10,523 |
| 3 | 156 | 29,644 | 92.6 dB | 6,862 |

The tone went out near RMS 5,660, so the recording is the microphone hearing the speaker through the
air and clipping, not a loopback inside the codec. Both I2S slots carry the one microphone. Ryan
heard the beep and said the recorded voice played back well.

## Still to observe

- Label each unit and assign its slot. Read the revision label on every board.
- Find and identify the two unseen Cardputers and the possible third ESP32.
- Check battery presence and capacity on each ESP32 from its own markings.
- Observe boot and input on every unit after flashing. A successful build is not a hardware test.
- Run a soak with Wi-Fi saved, and measure battery runtime.

## Public demo identity

On 2026-09-21 the public API resolved `ryanryanryanryan` to
`0x1da1a0e5f6a72b24c9ebd331cd265b7e0e140db3`. That is one address, not the full linked-wallet
list. The demo key was checked with unique query parameters: 401 with `cf-cache-status: BYPASS`
without it, 200 with `MISS` with it.
