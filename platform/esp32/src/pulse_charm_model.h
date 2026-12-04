#ifndef ANCHOR_PULSE_CHARM_MODEL_H
#define ANCHOR_PULSE_CHARM_MODEL_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

/*
 * The decisions behind the desk charm, with no LVGL, no Arduino and no I2C in them, so that
 * `host/charm.cpp` can run every one of them on a desktop.
 *
 *   - When the screen dims and when it goes dark (`idleState`).
 *   - What a stream of accelerometer samples means (`Motion`): a shake, the unit laid face down,
 *     picked back up, or turned over.
 *   - How the fidget wheel moves (`Spinner`): dragged by a finger, flung, slowed by friction, and
 *     settled on one segment.
 *   - The few pixels the companion drifts by so a static caption does not sit on the same AMOLED
 *     pixels for hours (`orbit`).
 *
 * The thresholds are chosen, not measured: none of these has been felt on the glass yet, and each one
 * says so next to its number. `docs/devices-esp32.md` ("The desk charm") lists what a unit has to
 * settle.
 */
namespace pulse_charm {

/* --------------------------------------------------------------------------------- idle -------- */

enum class Screen : uint8_t { Awake, Dim, Off };

/*
 * Dim after 30 s untouched, dark after 3 minutes on battery or 15 on USB.
 *
 * Dimming is for the room: a lit panel on a table is a light, and half a minute is long enough for
 * somebody reading it to have finished. Going dark is for the battery and for the AMOLED, whose
 * static captions and chips would otherwise sit on the same pixels for a whole offsite. On USB there
 * is no battery to save, so it waits longer, but it does still go dark: a charm on a cable left on a
 * table overnight is exactly the burn-in case. A touch, a shake or plugging it in brings it back.
 * All three numbers are a judgement, not a measurement.
 */
constexpr uint32_t DIM_AFTER_MS = 30u * 1000u;
constexpr uint32_t OFF_AFTER_BATTERY_MS = 3u * 60u * 1000u;
constexpr uint32_t OFF_AFTER_USB_MS = 15u * 60u * 1000u;

/* Percent of full brightness. 70 is what `pulse.ino` has always lit the panel at. */
constexpr uint8_t AWAKE_PERCENT = 70;
constexpr uint8_t DIM_PERCENT = 12;

inline Screen idleState(uint32_t idleMs, bool onUsb, bool faceDown)
{
	if (faceDown) return Screen::Off;
	if (idleMs >= (onUsb ? OFF_AFTER_USB_MS : OFF_AFTER_BATTERY_MS)) return Screen::Off;
	if (idleMs >= DIM_AFTER_MS) return Screen::Dim;
	return Screen::Awake;
}

/*
 * Where the companion's face and caption sit, a couple of pixels off true, moving one step every
 * `ORBIT_STEP_MS`. Even x offsets only, so the drift never by itself turns an even-column rectangle
 * into an odd one (`docs/devices-esp32.md`, the even-column rule; the flush snaps anyway).
 */
constexpr uint32_t ORBIT_STEP_MS = 2u * 60u * 1000u;

struct Offset {
	int8_t x;
	int8_t y;
};

inline Offset orbit(uint32_t nowMs)
{
	static constexpr Offset STEPS[4] = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
	return STEPS[(nowMs / ORBIT_STEP_MS) % 4u];
}

/* --------------------------------------------------------------------------------- motion ------ */

/* One accelerometer sample in milli-g, in the QMI8658's own axes. */
struct Accel {
	int16_t x = 0;
	int16_t y = 0;
	int16_t z = 0;
};

enum class MotionEvent : uint8_t {
	None,
	Shake,    /* a few sharp changes in a row: wake, and make the companion hop */
	FaceDown, /* lying flat with the glass to the table, and still: sleep */
	PickedUp, /* the end of a face-down rest: wake */
	Flip,     /* turned over through half a circle and settled: the companion tumbles */
};

/*
 * A small state machine over accelerometer samples, fed about 25 times a second.
 *
 * **Which way the glass faces is learned, not assumed.** The QMI8658 sits on the board under the
 * panel and nothing in this tree records which way up it is mounted, so "z positive" could be either
 * face. `learnUp()` is called with the current sample whenever a finger is on the glass: a person
 * touching a unit lying flat is looking at its screen, so the sign of gravity on z at that moment is
 * the screen-up sign. Until that has happened once, a unit never sleeps for lying face down (it does
 * still flip). `pulse_imu` keeps the learned sign in NVS.
 *
 * Thresholds, all chosen rather than measured:
 *   - settled: |g| within 0.8..1.2 g and no sample-to-sample change above 0.15 g, for 0.5 s;
 *   - a dominant axis: one component above 0.75 g;
 *   - a shake: three changes above 0.6 g within 0.5 s, then quiet for 1.2 s before the next one.
 */
class Motion {
 public:
	static constexpr int32_t SETTLE_MAG_LOW = 800;
	static constexpr int32_t SETTLE_MAG_HIGH = 1200;
	static constexpr int32_t SETTLE_JERK = 150;
	static constexpr uint32_t SETTLE_MS = 500;
	static constexpr int32_t DOMINANT = 750;
	static constexpr int32_t SHAKE_JERK = 600;
	static constexpr int SHAKE_HITS = 3;
	static constexpr uint32_t SHAKE_WINDOW_MS = 500;
	static constexpr uint32_t SHAKE_COOLDOWN_MS = 1200;

	/* -1 or +1 once learned, 0 until then. */
	int8_t upSign() const { return up_; }
	void setUpSign(int8_t sign) { up_ = sign > 0 ? 1 : sign < 0 ? -1 : 0; }

	/* Called with the current sample while a finger is on the glass. Returns true if this changed
	 * what was known, so the caller knows to store it. */
	bool learnUp(const Accel &a)
	{
		if (abs(a.z) < DOMINANT || abs(a.x) > 400 || abs(a.y) > 400) return false;
		const int8_t sign = a.z > 0 ? 1 : -1;
		if (sign == up_) return false;
		up_ = sign;
		return true;
	}

	bool faceDown() const { return settled_ == Pose{2, (int8_t)-up_} && up_ != 0; }

	MotionEvent feed(const Accel &a, uint32_t now)
	{
		MotionEvent event = MotionEvent::None;
		const int32_t jerk = have_ ? abs(a.x - last_.x) + abs(a.y - last_.y) + abs(a.z - last_.z) : 0;
		last_ = a;
		have_ = true;

		/* Shake. */
		if (jerk >= SHAKE_JERK && now - shakeAt_ >= SHAKE_COOLDOWN_MS) {
			if (hits_ == 0 || now - firstHit_ > SHAKE_WINDOW_MS) {
				hits_ = 0;
				firstHit_ = now;
			}
			if (++hits_ >= SHAKE_HITS) {
				hits_ = 0;
				shakeAt_ = now;
				event = MotionEvent::Shake;
			}
		}

		/* Orientation, only once still. */
		const int32_t mag = magnitude(a);
		const bool still = jerk <= SETTLE_JERK && mag >= SETTLE_MAG_LOW && mag <= SETTLE_MAG_HIGH;
		if (!still) {
			stillSince_ = 0;
			return event;
		}
		if (stillSince_ == 0) stillSince_ = now == 0 ? 1 : now;
		if (now - stillSince_ < SETTLE_MS) return event;

		const Pose pose = dominant(a);
		if (pose.axis < 0 || pose == settled_) return event;
		const Pose before = settled_;
		settled_ = pose;
		if (before.axis < 0) return event; /* the first settled pose is where it starts, not a move */

		const bool wasDown = up_ != 0 && before == Pose{2, (int8_t)-up_};
		const bool nowDown = up_ != 0 && pose == Pose{2, (int8_t)-up_};
		if (nowDown) return MotionEvent::FaceDown;
		if (pose.axis == before.axis && pose.sign == -before.sign) return MotionEvent::Flip;
		if (wasDown) return MotionEvent::PickedUp;
		return event;
	}

 private:
	struct Pose {
		int8_t axis = -1; /* 0 x, 1 y, 2 z */
		int8_t sign = 0;
		bool operator==(const Pose &other) const { return axis == other.axis && sign == other.sign; }
	};

	static int32_t magnitude(const Accel &a)
	{
		const float x = a.x;
		const float y = a.y;
		const float z = a.z;
		return (int32_t)sqrtf(x * x + y * y + z * z);
	}

	static Pose dominant(const Accel &a)
	{
		const int16_t values[3] = {a.x, a.y, a.z};
		for (int8_t axis = 0; axis < 3; axis++) {
			if (abs(values[axis]) >= DOMINANT) return Pose{axis, (int8_t)(values[axis] > 0 ? 1 : -1)};
		}
		return Pose{};
	}

	Accel last_;
	bool have_ = false;
	uint32_t stillSince_ = 0;
	Pose settled_;
	int8_t up_ = 0;
	int hits_ = 0;
	uint32_t firstHit_ = 0;
	uint32_t shakeAt_ = 0u - SHAKE_COOLDOWN_MS;
};

/* --------------------------------------------------------------------------------- the wheel --- */

/*
 * A wheel of `segments` equal slices that a finger drags round, flings, and lets go of.
 *
 * Angles are degrees, clockwise, in the wheel's own frame. The pointer sits at the top of the wheel,
 * so the segment under it is the one whose slice contains `POINTER - angle`. LVGL measures angles from
 * three o'clock, clockwise, which puts the top at 270.
 *
 * The feel is two frictions: one proportional to speed, so a hard flick sheds most of its speed early
 * and spins for a satisfying while, and a constant one, so it actually stops instead of creeping for
 * a minute. Then it eases onto the middle of whichever slice it stopped in, so it never rests on a
 * line. The constants are tuned in the simulator by eye; how it feels under a finger is unmeasured.
 */
class Spinner {
 public:
	static constexpr float POINTER = 270.0f;
	static constexpr float DRAG_PER_S = 0.9f;   /* proportional friction, 1/s */
	static constexpr float BRAKE = 70.0f;       /* constant friction, deg/s^2 */
	static constexpr float MAX_SPEED = 1800.0f; /* deg/s; a wild flick is still a spin */
	static constexpr float MIN_FLING = 40.0f;   /* deg/s; slower than this is a nudge, not a spin */
	static constexpr float SNAP_SPEED = 30.0f;  /* below this it eases onto the slice centre */

	explicit Spinner(int segments = 8) : segments_(segments < 1 ? 1 : segments) {}

	float angle() const { return angle_; }
	float speed() const { return velocity_; }
	bool moving() const { return state_ != State::Resting; }
	bool dragging() const { return state_ == State::Dragging; }
	int segments() const { return segments_; }

	void grab()
	{
		state_ = State::Dragging;
		velocity_ = 0.0f;
	}

	/* The finger moved the wheel by `delta` degrees over `dtMs`. */
	void drag(float delta, uint32_t dtMs)
	{
		if (state_ != State::Dragging) grab();
		angle_ = wrap(angle_ + delta);
		if (dtMs == 0) return;
		const float instant = delta * 1000.0f / (float)dtMs;
		/* The last few moves, not just the last one: the final read before a lift is the noisiest. */
		velocity_ = velocity_ * 0.4f + instant * 0.6f;
	}

	/* The finger lifted. Returns true if that set the wheel spinning. */
	bool release()
	{
		if (velocity_ > MAX_SPEED) velocity_ = MAX_SPEED;
		if (velocity_ < -MAX_SPEED) velocity_ = -MAX_SPEED;
		if (fabsf(velocity_) < MIN_FLING) {
			velocity_ = 0.0f;
			state_ = State::Snapping;
			return false;
		}
		state_ = State::Spinning;
		return true;
	}

	/* Spin with no finger, for a tap or a shake: `speed` deg/s, sign is direction. */
	void fling(float speed)
	{
		velocity_ = speed > MAX_SPEED ? MAX_SPEED : speed < -MAX_SPEED ? -MAX_SPEED : speed;
		state_ = State::Spinning;
	}

	/* Advance by `dtMs`. Returns true while anything is still moving. */
	bool step(uint32_t dtMs)
	{
		if (state_ == State::Resting || state_ == State::Dragging) return state_ == State::Dragging;
		const float dt = (float)dtMs / 1000.0f;
		if (state_ == State::Spinning) {
			const float sign = velocity_ > 0.0f ? 1.0f : -1.0f;
			float speed = fabsf(velocity_);
			speed -= speed * DRAG_PER_S * dt + BRAKE * dt;
			if (speed <= SNAP_SPEED) {
				state_ = State::Snapping;
				velocity_ = sign * SNAP_SPEED;
			} else {
				velocity_ = sign * speed;
			}
			angle_ = wrap(angle_ + velocity_ * dt);
			return true;
		}
		/* Snapping: ease towards the centre of the slice under the pointer. */
		const float target = centreAngle(segmentAt());
		float error = shortest(target - angle_);
		const float stepMax = 120.0f * dt + 0.05f;
		if (fabsf(error) <= stepMax) {
			angle_ = wrap(target);
			velocity_ = 0.0f;
			state_ = State::Resting;
			return false;
		}
		float move = error * 0.25f;
		if (fabsf(move) > stepMax) move = move > 0 ? stepMax : -stepMax;
		if (fabsf(move) < 0.2f) move = error > 0 ? 0.2f : -0.2f;
		angle_ = wrap(angle_ + move);
		return true;
	}

	/* The slice under the pointer, 0 .. segments-1. */
	int segmentAt() const
	{
		const float slice = 360.0f / (float)segments_;
		const float local = wrap(POINTER - angle_);
		int index = (int)(local / slice);
		if (index >= segments_) index = segments_ - 1;
		return index;
	}

	/* The wheel angle that puts the middle of `segment` under the pointer. */
	float centreAngle(int segment) const
	{
		const float slice = 360.0f / (float)segments_;
		return wrap(POINTER - ((float)segment + 0.5f) * slice);
	}

	static float wrap(float degrees)
	{
		float out = fmodf(degrees, 360.0f);
		if (out < 0.0f) out += 360.0f;
		return out;
	}

	static float shortest(float degrees)
	{
		float out = wrap(degrees);
		if (out > 180.0f) out -= 360.0f;
		return out;
	}

 private:
	enum class State : uint8_t { Resting, Dragging, Spinning, Snapping };

	int segments_;
	float angle_ = 0.0f;
	float velocity_ = 0.0f;
	State state_ = State::Resting;
};

}  // namespace pulse_charm

#endif /* ANCHOR_PULSE_CHARM_MODEL_H */
