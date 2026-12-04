/* Checks happen inside assert(), so an NDEBUG build would test nothing. */
#undef NDEBUG

#include "../pulse/pulse_charm_model.h"

#include <cassert>
#include <cmath>

using pulse_charm::Accel;
using pulse_charm::Motion;
using pulse_charm::MotionEvent;
using pulse_charm::Screen;
using pulse_charm::Spinner;

namespace {

Accel g(int16_t x, int16_t y, int16_t z)
{
	Accel a;
	a.x = x;
	a.y = y;
	a.z = z;
	return a;
}

/* Hold one still reading for `ms` at 25 Hz and return the first event that came out of it. */
MotionEvent hold(Motion &motion, const Accel &a, uint32_t &now, uint32_t ms)
{
	MotionEvent first = MotionEvent::None;
	for (uint32_t t = 0; t < ms; t += 40) {
		now += 40;
		const MotionEvent e = motion.feed(a, now);
		if (first == MotionEvent::None) first = e;
	}
	return first;
}

/* Swing through the air between two still poses, which is what turning a unit over looks like. */
void swing(Motion &motion, uint32_t &now)
{
	for (int i = 0; i < 4; i++) {
		now += 40;
		motion.feed(g(300, 900, 0), now);
	}
}

float run(Spinner &wheel, uint32_t ms)
{
	for (uint32_t t = 0; t < ms && wheel.step(16); t += 16) {
	}
	return wheel.angle();
}

}  // namespace

int main()
{
	/* ------------------------------------------------------------------------------ idle ------- */
	assert(pulse_charm::idleState(0, false, false) == Screen::Awake);
	assert(pulse_charm::idleState(29999, false, false) == Screen::Awake);
	assert(pulse_charm::idleState(30000, false, false) == Screen::Dim);
	assert(pulse_charm::idleState(3u * 60u * 1000u, false, false) == Screen::Off);
	/* On USB it stays lit, dimmed, for longer, and still goes dark in the end. */
	assert(pulse_charm::idleState(3u * 60u * 1000u, true, false) == Screen::Dim);
	assert(pulse_charm::idleState(15u * 60u * 1000u, true, false) == Screen::Off);
	/* Face down is dark at once, touched a moment ago or not. */
	assert(pulse_charm::idleState(0, true, true) == Screen::Off);

	/* The drift never moves x by an odd number of pixels, and comes back to where it started. */
	for (uint32_t t = 0; t < 4u * pulse_charm::ORBIT_STEP_MS; t += pulse_charm::ORBIT_STEP_MS) {
		const auto offset = pulse_charm::orbit(t);
		assert(offset.x % 2 == 0);
		assert(offset.x >= 0 && offset.x <= 2 && offset.y >= 0 && offset.y <= 2);
	}
	assert(pulse_charm::orbit(0).x == pulse_charm::orbit(4u * pulse_charm::ORBIT_STEP_MS).x);

	/* ---------------------------------------------------------------------------- motion ------ */
	{
		/* Lying flat and untouched: the screen-up sign is not known, so face down is not either.
		 * Turning it over is still a flip. */
		Motion motion;
		uint32_t now = 0;
		assert(hold(motion, g(0, 0, 1000), now, 1000) == MotionEvent::None);
		swing(motion, now);
		assert(hold(motion, g(0, 0, -1000), now, 1000) == MotionEvent::Flip);
		assert(!motion.faceDown());
	}
	{
		/* Touched while flat with z negative: the screen faces -z on this unit. */
		Motion motion;
		uint32_t now = 0;
		assert(hold(motion, g(0, 0, -1000), now, 1000) == MotionEvent::None);
		assert(motion.learnUp(g(20, -30, -1010)));
		assert(!motion.learnUp(g(20, -30, -1010))); /* nothing new to store */
		assert(motion.upSign() == -1);
		/* Held upright, then laid face down: sleep. */
		swing(motion, now);
		assert(hold(motion, g(0, 1000, 0), now, 1000) == MotionEvent::None);
		swing(motion, now);
		assert(hold(motion, g(0, 0, 1000), now, 1000) == MotionEvent::FaceDown);
		assert(motion.faceDown());
		/* Picked up to upright: wake. */
		swing(motion, now);
		assert(hold(motion, g(0, 1000, 0), now, 1000) == MotionEvent::PickedUp);
		/* Upright, turned upside down: a flip. */
		swing(motion, now);
		assert(hold(motion, g(0, -1000, 0), now, 1000) == MotionEvent::Flip);
		/* Face down, then straight over onto its back: that is the flip it looks like. */
		swing(motion, now);
		assert(hold(motion, g(0, 0, 1000), now, 1000) == MotionEvent::FaceDown);
		swing(motion, now);
		assert(hold(motion, g(0, 0, -1000), now, 1000) == MotionEvent::Flip);
		assert(!motion.faceDown());
	}
	{
		/* Not learned from a unit held at an angle: z alone is not the screen's direction then. */
		Motion motion;
		assert(!motion.learnUp(g(600, 0, 800)));
		assert(motion.upSign() == 0);
	}
	{
		/* A shake: sharp changes in a row. One event, then a cool-down. */
		Motion motion;
		uint32_t now = 0;
		int shakes = 0;
		for (int i = 0; i < 12; i++) {
			now += 40;
			if (motion.feed(g(0, 0, (i % 2) ? 1900 : 100), now) == MotionEvent::Shake) shakes++;
		}
		assert(shakes == 1);
		/* Still on a table is never a shake, however long. */
		Motion calm;
		now = 0;
		for (int i = 0; i < 500; i++) {
			now += 40;
			assert(calm.feed(g(10, -5, 1000 + (i % 3)), now) != MotionEvent::Shake);
		}
		/* Setting it down hard once is not a shake either. */
		Motion bump;
		now = 0;
		hold(bump, g(0, 0, 1000), now, 600);
		now += 40;
		assert(bump.feed(g(0, 0, 1900), now) == MotionEvent::None);
		assert(hold(bump, g(0, 0, 1000), now, 600) == MotionEvent::None);
	}

	/* ----------------------------------------------------------------------------- wheel ------ */
	{
		Spinner wheel(8);
		/* Resting, the slice under the pointer is the one whose centre is at the top. */
		for (int s = 0; s < 8; s++) {
			Spinner at(8);
			at.drag(at.centreAngle(s), 0);
			assert(at.segmentAt() == s);
		}
		/* A flick spins, slows, stops, and stops on the middle of a slice. */
		wheel.fling(1200.0f);
		assert(wheel.moving());
		const float rest = run(wheel, 60000);
		assert(!wheel.moving());
		const float centre = wheel.centreAngle(wheel.segmentAt());
		assert(std::fabs(Spinner::shortest(rest - centre)) < 0.01f);
	}
	{
		/* Faster flicks travel further, and every flick stops within half a minute. */
		Spinner slow(8);
		Spinner fast(8);
		slow.fling(300.0f);
		fast.fling(1500.0f);
		uint32_t slowMs = 0;
		uint32_t fastMs = 0;
		float slowTravel = 0;
		float fastTravel = 0;
		for (; slow.step(16) && slowMs < 30000; slowMs += 16) slowTravel += std::fabs(slow.speed()) * 0.016f;
		for (; fast.step(16) && fastMs < 30000; fastMs += 16) fastTravel += std::fabs(fast.speed()) * 0.016f;
		assert(slowMs < 30000 && fastMs < 30000);
		assert(fastTravel > slowTravel * 2.0f);
	}
	{
		/* A drag carries the finger's speed into the fling; a slow nudge only settles. */
		Spinner wheel(8);
		wheel.grab();
		for (int i = 0; i < 5; i++) wheel.drag(12.0f, 15); /* 800 deg/s */
		assert(wheel.speed() > 600.0f);
		assert(wheel.release());
		Spinner nudge(8);
		nudge.grab();
		nudge.drag(5.0f, 400);
		assert(!nudge.release());
		run(nudge, 5000);
		assert(!nudge.moving());
		assert(std::fabs(Spinner::shortest(nudge.angle() - nudge.centreAngle(nudge.segmentAt()))) < 0.01f);
		/* Backwards works too, and wildly fast is capped. */
		Spinner back(8);
		back.fling(-99999.0f);
		assert(back.speed() == -Spinner::MAX_SPEED);
		run(back, 60000);
		assert(!back.moving());
	}
	return 0;
}
