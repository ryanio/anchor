#ifndef ANCHOR_PULSE_AUDIO_H
#define ANCHOR_PULSE_AUDIO_H

#include <stdint.h>

/*
 * Short chirps through the ES8311 codec and the speaker, for the desk charm.
 *
 * `audio/audio.ino` proved the speaker and the microphone on 2026-09-25 with Waveshare's `es8311.c`
 * driver. This module brings playback into `pulse/` without that driver, because a new library needs
 * a human's approval: it writes the same registers that driver writes for a 4.096 MHz MCLK, 16 kHz,
 * 16-bit, slave-mode setup (each one cited in `pulse_audio.cpp`), over the shared `Wire` bus, and
 * plays through the ESP32 core's own `ESP_I2S`. The register values are copied, not re-derived; that
 * the copy sounds the same on the glass has **not** been heard yet.
 *
 * Playback runs on its own FreeRTOS task, so a chirp never holds up a frame: `play()` drops a number
 * in a queue and returns. The amplifier (GPIO 46) is enabled only around a chirp, which keeps its
 * hiss and its current off the rest of the time.
 *
 * Volume is low on purpose: 60 of 100 in the driver's scale, against the 70 the loopback test used,
 * and chirps at about -16 dBFS against its -12. At 70 the microphone clipped on the unit's own
 * speaker, which matters for a future that listens; for playback alone it is a reminder that this
 * speaker is loud at a desk.
 */
namespace pulse_audio {

enum class Chirp : uint8_t {
	Tap,    /* a short bright blip */
	Hop,    /* a rising boing */
	Tumble, /* a falling whistle */
	Charge, /* three rising notes */
	Tick,   /* a tiny click, for the fidget wheel passing a line */
	Win,    /* the wheel has landed */
};

/* Configure the codec and start I2S. False if the codec does not answer as an ES8311. */
bool begin();

bool ready();

/* Queue a chirp. Never blocks; a chirp queued while three are waiting is dropped. */
void play(Chirp chirp);

/* The speaker's volume, 0-100 on the driver's scale. 0 is silent: nothing is queued and the
 * amplifier stays off. Settings' Sound tile chooses between off, quiet and the default 60. */
void setVolume(uint8_t percent);
uint8_t volume();

/* For the boot banner. */
const char *describe();

}  // namespace pulse_audio

#endif /* ANCHOR_PULSE_AUDIO_H */
