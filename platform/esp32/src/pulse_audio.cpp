#include "pulse_audio.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <stdio.h>

#ifndef ANCHOR_SIMULATOR
#include <ESP_I2S.h>
#endif

namespace pulse_audio {
namespace {

constexpr uint8_t CODEC_ADDR = 0x18;

/* The driver's `voice_volume_set` maps 0..100 to register 0x32 as `v * 256 / 100 - 1`. */
constexpr int VOLUME = 60;
constexpr uint8_t VOLUME_REG = (uint8_t)(VOLUME * 256 / 100 - 1);
uint8_t volumePercent = VOLUME;

uint8_t volumeReg(uint8_t percent)
{
	return percent == 0 ? 0 : (uint8_t)(percent * 256 / 100 - 1);
}

bool ok = false;
char banner[72] = "audio: not started";

int readReg(uint8_t reg)
{
	Wire.beginTransmission(CODEC_ADDR);
	Wire.write(reg);
	if (Wire.endTransmission(false) != 0) return -1;
	if (Wire.requestFrom((int)CODEC_ADDR, 1) != 1) return -1;
	return Wire.read();
}

bool writeReg(uint8_t reg, uint8_t value)
{
	Wire.beginTransmission(CODEC_ADDR);
	Wire.write(reg);
	Wire.write(value);
	return Wire.endTransmission(true) == 0;
}

/* Read-modify-write, for the three registers the driver treats that way. */
bool updateReg(uint8_t reg, uint8_t keep, uint8_t set)
{
	const int now = readReg(reg);
	if (now < 0) return false;
	return writeReg(reg, (uint8_t)((now & keep) | set));
}

/*
 * The codec, configured for playback.
 *
 * Each write is the one `es8311.c` (Espressif, Apache-2.0, in the vendor's `15_ES8311` example at the
 * commit `platform/toolchain.json` pins) makes for the configuration `audio/audio.ino` passed it:
 * MCLK from its pin at 16000 * 256 = 4,096,000 Hz, 16 kHz, 16 bits in and out, slave mode. The clock
 * coefficients are that file's table row `{4096000, 16000, 0x01, 0x00, 0x01, 0x01, 0x00, 0x00, 0xff,
 * 0x04, 0x10, 0x10}`. The microphone writes (0x14, 0x16, 0x17) are left out because nothing here
 * records.
 */
bool configureCodec()
{
	/* es8311_init: reset, then the power-on command. */
	bool good = writeReg(0x00, 0x1F) && writeReg(0x00, 0x00) && writeReg(0x00, 0x80);
	/* es8311_clock_config: every clock on, MCLK from the MCLK pin, not inverted; SCLK not inverted. */
	good = good && writeReg(0x01, 0x3F) && updateReg(0x06, (uint8_t)~0x20, 0x00);
	/* es8311_sample_frequency_config with that row: pre_div 1, pre_multi x1, adc/dac div 1, single
	 * speed, OSR 0x10, LRCK divider 0x00FF, BCLK divider 4. */
	good = good && updateReg(0x02, 0x07, 0x00) && writeReg(0x03, 0x10) && writeReg(0x04, 0x10) &&
	       writeReg(0x05, 0x00) && updateReg(0x06, 0xE0, 0x03) && updateReg(0x07, 0xC0, 0x00) &&
	       writeReg(0x08, 0xFF);
	/* es8311_fmt_config: slave serial port, 16-bit I2S in and out. */
	good = good && updateReg(0x00, 0xBF, 0x00) && writeReg(0x09, 0x0C) && writeReg(0x0A, 0x0C);
	/* The rest of es8311_init: analog up, PGA and ADC modulator, DAC up, HP drive on, ADC EQ bypass,
	 * DAC EQ bypass. */
	good = good && writeReg(0x0D, 0x01) && writeReg(0x0E, 0x02) && writeReg(0x12, 0x00) &&
	       writeReg(0x13, 0x10) && writeReg(0x1C, 0x6A) && writeReg(0x37, 0x08);
	/* es8311_voice_volume_set. */
	good = good && writeReg(0x32, volumePercent == VOLUME ? VOLUME_REG : volumeReg(volumePercent));
	return good;
}

const char *nameOf(Chirp chirp)
{
	switch (chirp) {
		case Chirp::Hop: return "hop";
		case Chirp::Tumble: return "tumble";
		case Chirp::Charge: return "charge";
		case Chirp::Tick: return "tick";
		case Chirp::Win: return "win";
		case Chirp::Tap:
		default: return "tap";
	}
}

#ifndef ANCHOR_SIMULATOR

/* The pins are Waveshare's (`pin_config.h` at the pinned vendor commit), as `audio/audio.ino` and the
 * table in `docs/devices-esp32.md` ("The microphone and speaker") give them. No microphone pin: this
 * module only plays, so I2S is started transmit-only. */
constexpr int8_t I2S_MCLK = 16;
constexpr int8_t I2S_BCLK = 9;
constexpr int8_t I2S_WS = 45;
constexpr int8_t I2S_DOUT = 8;
constexpr uint8_t SPEAKER_AMP_EN = 46;
constexpr uint32_t RATE = 16000;
/* About -16 dBFS. The loopback test's tone was 8000 (about -12). */
constexpr float AMPLITUDE = 5200.0f;

/* ---------------------------------------------------------------------------------- the sounds - */

struct Sweep {
	uint16_t from_hz;
	uint16_t to_hz;
	uint16_t ms;
};

struct Sound {
	Sweep parts[3];
	uint8_t count;
};

const Sound &soundFor(Chirp chirp)
{
	static const Sound tap = {{{1800, 2300, 35}}, 1};
	static const Sound hop = {{{520, 1250, 130}}, 1};
	static const Sound tumble = {{{1500, 380, 260}}, 1};
	static const Sound charge = {{{1047, 1047, 80}, {1319, 1319, 80}, {1568, 1700, 140}}, 3};
	static const Sound tick = {{{3200, 3000, 6}}, 1};
	static const Sound win = {{{784, 784, 70}, {1175, 1175, 70}, {1568, 1568, 120}}, 3};
	switch (chirp) {
		case Chirp::Hop: return hop;
		case Chirp::Tumble: return tumble;
		case Chirp::Charge: return charge;
		case Chirp::Tick: return tick;
		case Chirp::Win: return win;
		case Chirp::Tap:
		default: return tap;
	}
}

I2SClass i2s;
QueueHandle_t queue = nullptr;

constexpr size_t CHUNK = 128; /* stereo frames per write */

void writeSilence(uint32_t ms)
{
	static int16_t zeros[CHUNK * 2] = {0};
	uint32_t frames = RATE * ms / 1000u;
	while (frames > 0) {
		const uint32_t n = frames > CHUNK ? CHUNK : frames;
		i2s.write((const uint8_t *)zeros, n * 2 * sizeof(int16_t));
		frames -= n;
	}
}

/* A sine sweep with a 4 ms attack and an exponential tail, so nothing clicks at either end. */
void writeSweep(const Sweep &sweep)
{
	int16_t out[CHUNK * 2];
	const uint32_t total = RATE * sweep.ms / 1000u;
	const uint32_t attack = RATE * 4u / 1000u;
	float phase = 0.0f;
	uint32_t at = 0;
	while (at < total) {
		const uint32_t n = total - at > CHUNK ? CHUNK : total - at;
		for (uint32_t i = 0; i < n; i++, at++) {
			const float t = (float)at / (float)total;
			const float hz = (float)sweep.from_hz + ((float)sweep.to_hz - (float)sweep.from_hz) * t;
			phase += 2.0f * (float)M_PI * hz / (float)RATE;
			if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
			float envelope = at < attack ? (float)at / (float)attack : 1.0f;
			envelope *= expf(-3.0f * t);
			const int16_t sample = (int16_t)(sinf(phase) * AMPLITUDE * envelope);
			out[i * 2] = sample;
			out[i * 2 + 1] = sample;
		}
		i2s.write((const uint8_t *)out, n * 2 * sizeof(int16_t));
	}
}

void player(void *)
{
	bool amp = false;
	for (;;) {
		uint8_t next = 0;
		/* With the amplifier on, wait a little for another chirp before switching it off, so a burst
		 * of ticks from the wheel does not toggle it for each one. */
		if (xQueueReceive(queue, &next, amp ? pdMS_TO_TICKS(300) : portMAX_DELAY) != pdTRUE) {
			writeSilence(10);
			digitalWrite(SPEAKER_AMP_EN, LOW);
			amp = false;
			continue;
		}
		if (!amp) {
			digitalWrite(SPEAKER_AMP_EN, HIGH);
			amp = true;
			writeSilence(15);
		}
		const Sound &sound = soundFor((Chirp)next);
		for (uint8_t i = 0; i < sound.count; i++) writeSweep(sound.parts[i]);
		writeSilence(10);
	}
}

#endif

}  // namespace

bool begin()
{
	ok = false;
	const int id1 = readReg(0xFD);
	const int id2 = readReg(0xFE);
	if (id1 != 0x83 || id2 != 0x11) {
		snprintf(banner, sizeof(banner), "audio: no ES8311 at 0x%02X (id %d %d)", CODEC_ADDR, id1, id2);
		return false;
	}
#ifdef ANCHOR_SIMULATOR
	ok = configureCodec();
#else
	pinMode(SPEAKER_AMP_EN, OUTPUT);
	digitalWrite(SPEAKER_AMP_EN, LOW);
	/* The codec runs from MCLK, so I2S starts before the codec is configured, as in `audio.ino`. */
	i2s.setPins(I2S_BCLK, I2S_WS, I2S_DOUT, -1, I2S_MCLK);
	if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
		snprintf(banner, sizeof(banner), "audio: I2S did not start");
		return false;
	}
	if (!configureCodec()) {
		snprintf(banner, sizeof(banner), "audio: ES8311 did not take its configuration");
		i2s.end();
		return false;
	}
	queue = xQueueCreate(3, sizeof(uint8_t));
	/* Core 0 at low priority: the radio outranks it there, and the loop that draws is on core 1. */
	ok = queue != nullptr &&
	     xTaskCreatePinnedToCore(player, "pulse-audio", 3072, nullptr, 1, nullptr, 0) == pdPASS;
#endif
	snprintf(banner, sizeof(banner), ok ? "audio: ES8311 at 0x%02X, volume %d" : "audio: ES8311 at 0x%02X, not started",
	         CODEC_ADDR, VOLUME);
	return ok;
}

bool ready()
{
	return ok;
}

void play(Chirp chirp)
{
	/* Printed even when nothing can play it, so a run on a unit or in the simulator says what it
	 * would have heard. Ticks are too frequent to be worth a line each. */
	if (chirp != Chirp::Tick) Serial.printf("anchor-pulse-lvgl: chirp %s\n", nameOf(chirp));
	if (!ok || volumePercent == 0) return;
#ifndef ANCHOR_SIMULATOR
	const uint8_t id = (uint8_t)chirp;
	xQueueSend(queue, &id, 0);
#endif
}

void setVolume(uint8_t percent)
{
	if (percent > 100) percent = 100;
	volumePercent = percent;
	/* The codec shares `Wire` with touch and the IMU, all on this loop, so this cannot collide. */
	if (ok && percent > 0) writeReg(0x32, volumeReg(percent));
}

uint8_t volume()
{
	return volumePercent;
}

const char *describe()
{
	return banner;
}

}  // namespace pulse_audio
