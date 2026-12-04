#include "pulse_imu.h"

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <stdio.h>

namespace pulse_imu {
namespace {

/* Every number here is the one `sensors/sensors.ino` wrote and read back on the measured unit. */
constexpr uint8_t ADDR = 0x6B;
constexpr uint8_t REG_WHO_AM_I = 0x00;
constexpr uint8_t WHO_AM_I = 0x05;
constexpr uint8_t REG_CTRL1 = 0x02; /* 0x40: register address auto-increment */
constexpr uint8_t REG_CTRL2 = 0x03; /* 0x04: accelerometer ±2 g, the scale the 1.05 g reading used */
constexpr uint8_t REG_CTRL7 = 0x08; /* 0x01: accelerometer on, gyroscope off */
constexpr uint8_t REG_AX_L = 0x35;  /* x, y, z, little-endian int16 */
/* ±2 g over a signed 16-bit range. The control: 1.05 g came out of this factor on gravity. */
constexpr int32_t LSB_PER_G = 16384;

constexpr uint32_t SAMPLE_MS = 40;

/* Where the learned screen-up sign is kept: "up" or "down" for the sign of z with the glass up. */
constexpr const char *STORE = "anchor-ui";
constexpr const char *UP_KEY = "imu-up";

bool ready = false;
uint32_t last_at = 0;
pulse_charm::Motion motion;
char banner[80] = "imu: not started";

int readReg(uint8_t reg)
{
	Wire.beginTransmission(ADDR);
	Wire.write(reg);
	if (Wire.endTransmission(true) != 0) return -1;
	if (Wire.requestFrom((int)ADDR, 1) != 1) return -1;
	return Wire.read();
}

bool writeReg(uint8_t reg, uint8_t value)
{
	Wire.beginTransmission(ADDR);
	Wire.write(reg);
	Wire.write(value);
	return Wire.endTransmission(true) == 0;
}

int16_t milliG(uint8_t low, uint8_t high)
{
	const int16_t raw = (int16_t)((uint16_t)high << 8 | low);
	return (int16_t)((int32_t)raw * 1000 / LSB_PER_G);
}

bool readAccel(pulse_charm::Accel &out)
{
	Wire.beginTransmission(ADDR);
	Wire.write(REG_AX_L);
	if (Wire.endTransmission(false) != 0) return false;
	if (Wire.requestFrom((int)ADDR, 6) != 6) return false;
	uint8_t b[6];
	for (int i = 0; i < 6; i++) {
		const int v = Wire.read();
		if (v < 0) return false;
		b[i] = (uint8_t)v;
	}
	out.x = milliG(b[0], b[1]);
	out.y = milliG(b[2], b[3]);
	out.z = milliG(b[4], b[5]);
	return true;
}

void loadUp()
{
	Preferences prefs;
	if (!prefs.begin(STORE, true)) return;
	const String saved = prefs.getString(UP_KEY, "");
	prefs.end();
	if (saved == "up") motion.setUpSign(1);
	if (saved == "down") motion.setUpSign(-1);
}

void saveUp()
{
	Preferences prefs;
	if (!prefs.begin(STORE, false)) return;
	prefs.putString(UP_KEY, motion.upSign() > 0 ? "up" : "down");
	prefs.end();
}

}  // namespace

bool begin()
{
	ready = false;
	const int who = readReg(REG_WHO_AM_I);
	if (who != WHO_AM_I) {
		snprintf(banner, sizeof(banner), "imu: no QMI8658 at 0x%02X (who_am_i %d)", ADDR, who);
		return false;
	}
	ready = writeReg(REG_CTRL1, 0x40) && writeReg(REG_CTRL2, 0x04) && writeReg(REG_CTRL7, 0x01);
	/* The same check `sensors/` relied on: the registers read back as written. */
	ready = ready && readReg(REG_CTRL2) == 0x04 && readReg(REG_CTRL7) == 0x01;
	if (!ready) {
		snprintf(banner, sizeof(banner), "imu: QMI8658 at 0x%02X did not take its configuration", ADDR);
		return false;
	}
	loadUp();
	snprintf(banner, sizeof(banner), "imu: QMI8658 at 0x%02X, screen-up %s", ADDR,
	         motion.upSign() == 0 ? "not learned yet" : motion.upSign() > 0 ? "+z" : "-z");
	return true;
}

bool present()
{
	return ready;
}

pulse_charm::MotionEvent tick(uint32_t now, bool touching)
{
	if (!ready || now - last_at < SAMPLE_MS) return pulse_charm::MotionEvent::None;
	last_at = now;
	pulse_charm::Accel sample;
	if (!readAccel(sample)) return pulse_charm::MotionEvent::None;
	if (touching && motion.learnUp(sample)) {
		saveUp();
		Serial.printf("anchor-pulse-lvgl: imu learned screen-up is %sz\n", motion.upSign() > 0 ? "+" : "-");
	}
	return motion.feed(sample, now);
}

bool faceDown()
{
	return ready && motion.faceDown();
}

const char *describe()
{
	return banner;
}

}  // namespace pulse_imu
