#include "pulse_charm.h"

#include <Arduino.h>
#include <stdio.h>

#include "pulse_audio.h"
#include "pulse_companion.h"
#include "pulse_imu.h"

namespace pulse_charm {
namespace {

Hooks hooks;
Screen shown = Screen::Awake;
uint32_t last_use = 0;
uint32_t touched_at = 0;
bool swallowing = false;
bool usb_known = false;
bool usb_before = false;
Offset drift = {0, 0};
char banner[96] = "charm: not started";
uint8_t awake = AWAKE_PERCENT;

void apply(Screen next)
{
	if (next == shown) return;
	const Screen before = shown;
	shown = next;
	if (before == Screen::Off && hooks.panel != nullptr) hooks.panel(true);
	if (next == Screen::Off) {
		if (hooks.brightness != nullptr) hooks.brightness(0);
		if (hooks.panel != nullptr) hooks.panel(false);
		Serial.printf("anchor-pulse-lvgl: screen off\n");
		return;
	}
	if (hooks.brightness != nullptr) {
		hooks.brightness(next == Screen::Dim ? (awake < DIM_PERCENT ? awake : DIM_PERCENT) : awake);
	}
	if (before == Screen::Off) Serial.printf("anchor-pulse-lvgl: screen on\n");
}

void wake(uint32_t now)
{
	last_use = now;
	apply(Screen::Awake);
}

}  // namespace

void begin(const Hooks &with)
{
	hooks = with;
	last_use = millis();
	shown = Screen::Awake;
	pulse_imu::begin();
	pulse_audio::begin();
	snprintf(banner, sizeof(banner), "charm: dim %lus, off %lus battery / %lus usb; %s",
	         (unsigned long)(DIM_AFTER_MS / 1000u), (unsigned long)(OFF_AFTER_BATTERY_MS / 1000u),
	         (unsigned long)(OFF_AFTER_USB_MS / 1000u), pulse_imu::present() ? "imu on" : "no imu");
}

bool noteTouch()
{
	const uint32_t now = millis();
	touched_at = now;
	if (shown == Screen::Off) {
		swallowing = true;
		wake(now);
		pulse_audio::play(pulse_audio::Chirp::Tap);
		return false;
	}
	last_use = now;
	if (shown == Screen::Dim) apply(Screen::Awake);
	/* The rest of the contact that woke the panel is swallowed too, up to the lift. */
	return !swallowing;
}

void noteActivity()
{
	last_use = millis();
	if (shown != Screen::Awake) apply(Screen::Awake);
}

bool screenOff()
{
	return shown == Screen::Off;
}

void tick(uint32_t now, const pulse_power::Battery &battery)
{
	/* A contact is over once nothing has been reported for a few reads. */
	const bool touching = now - touched_at < 60u;
	if (!touching) swallowing = false;

	switch (pulse_imu::tick(now, touching)) {
		case MotionEvent::Shake:
			wake(now);
			pulse_companion::react(pulse_companion::Reaction::Hop);
			pulse_audio::play(pulse_audio::Chirp::Hop);
			break;
		case MotionEvent::Flip:
			wake(now);
			pulse_companion::react(pulse_companion::Reaction::Tumble);
			pulse_audio::play(pulse_audio::Chirp::Tumble);
			break;
		case MotionEvent::PickedUp:
			wake(now);
			break;
		case MotionEvent::FaceDown:
		case MotionEvent::None:
		default:
			break;
	}

	/* The cable going in. The first reading after boot is where it starts, not a change. */
	if (battery.pmu) {
		if (usb_known && battery.usb && !usb_before) {
			wake(now);
			pulse_companion::react(pulse_companion::Reaction::Charge);
			pulse_audio::play(pulse_audio::Chirp::Charge);
		}
		usb_known = true;
		usb_before = battery.usb;
	}

	/* An unknown supply counts as battery: the shorter timeout is the safe one to be wrong with. */
	const bool on_usb = battery.pmu && battery.usb;
	apply(idleState(now - last_use, on_usb, pulse_imu::faceDown()));

	/* A face-down rest keeps resetting nothing; picking it up wakes it via `PickedUp` or `Flip`. */
	const Offset next = orbit(now);
	if (next.x != drift.x || next.y != drift.y) {
		drift = next;
		pulse_companion::drift(drift.x, drift.y);
	}
}

void setBrightness(uint8_t percent)
{
	if (percent > 100) percent = 100;
	awake = percent;
	if (shown == Screen::Awake && hooks.brightness != nullptr) hooks.brightness(awake);
}

uint8_t brightness()
{
	return awake;
}

const char *describe()
{
	return banner;
}

}  // namespace pulse_charm
