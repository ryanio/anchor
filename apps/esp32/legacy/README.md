# Legacy ESP32 host link

The first firmware for the Waveshare ESP32-S3-Touch-AMOLED-1.8: the host renders an Anchor surface,
sends it down the USB cable in the binary pixel protocol (`src/anchor_pulse.{c,h}`), and this
firmware blits it. The supported firmware is [`apps/esp32/pulse/`](../pulse), which fetches and
draws on the device.

This directory is parked here for removal. `platform/esp32/README.md` holds its history and the
hardware findings, which outlive it.

| Path | What |
|---|---|
| `app/` | the sketch: transport, framebuffer, and the Wi-Fi setup screen it draws itself |
| `src/anchor_pulse.{c,h}` | the protocol decoder, C99 |
| `host/conformance.c` | the decoder as a desktop binary, driven by `apps/streamdeck/src/adapters/esp32-firmware.test.ts` |
| `sim/` | the whole sketch on a desktop, `sim/run.sh`, and `sim/wifi_setup.test.ts` |
| `tools/` | host-side bring-up and measurement over the cable |
| `platformio.ini` | an alternative build nothing runs |
