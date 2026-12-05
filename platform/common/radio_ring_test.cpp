#include "radio_ring.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond)                                                                    \
	do {                                                                               \
		if (!(cond)) {                                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
			exit(1);                                                                   \
		}                                                                              \
	} while (0)

int main()
{
	radio_ring::Ring<4, 8> ring;
	radio_ring::Frame<8> out;
	const uint8_t from[6] = {1, 2, 3, 4, 5, 6};
	CHECK(!ring.pop(out));
	CHECK(ring.usable() == 3);

	// Oldest first, with the sender and the length kept.
	const uint8_t a[3] = {10, 11, 12};
	const uint8_t b[1] = {20};
	CHECK(ring.push(from, a, sizeof(a)));
	CHECK(ring.push(nullptr, b, sizeof(b)));
	CHECK(ring.pop(out) && out.len == 3 && out.data[2] == 12 && out.from[5] == 6);
	CHECK(ring.pop(out) && out.len == 1 && out.data[0] == 20 && out.from[0] == 0);
	CHECK(!ring.pop(out));

	// Full drops the newest and counts it; what was already waiting is untouched.
	for (uint8_t i = 0; i < 3; i++) {
		CHECK(ring.push(from, &i, 1));
	}
	const uint8_t late = 99;
	CHECK(!ring.push(from, &late, 1));
	CHECK(ring.dropped() == 1);
	for (uint8_t i = 0; i < 3; i++) {
		CHECK(ring.pop(out) && out.len == 1 && out.data[0] == i);
	}
	CHECK(!ring.pop(out));

	// Empty and oversized frames are refused rather than truncated.
	const uint8_t big[9] = {};
	CHECK(!ring.push(from, big, sizeof(big)));
	CHECK(!ring.push(from, big, 0));
	CHECK(!ring.push(from, nullptr, 1));
	CHECK(ring.rejected() == 3);

	// Wraps around its slots indefinitely.
	for (int round = 0; round < 1000; round++) {
		const uint8_t v = (uint8_t)round;
		CHECK(ring.push(from, &v, 1));
		CHECK(ring.pop(out) && out.data[0] == v);
	}

	// Clear forgets what is waiting.
	CHECK(ring.push(from, a, 1) && ring.push(from, a, 1));
	ring.clear();
	CHECK(!ring.pop(out));
	return 0;
}
