#include "bounded_read.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>

// The response body wait loop that replaced Arduino's Stream::timedRead in standalone.cpp. The
// firmware rebooted when that loop spun for its whole 8 s timeout on a cancelled request without
// yielding, so the properties checked here are the two that would have caught it: a request that
// is no longer allowed returns at once, and every wait for a byte yields.
namespace {

struct Fake {
	uint32_t clock = 0;
	std::string bytes;
	size_t at = 0;
	// The byte index from which nothing arrives, to model a body that stalls mid stream.
	size_t stallAt = SIZE_MAX;
	bool allowed = true;
	int reads = 0;
	int yields = 0;

	size_t run(char *out, size_t length, uint32_t timeout)
	{
		return anchor_body::readBounded(
		    out, length, timeout, [&] { return allowed; },
		    [&]() -> int {
			    reads++;
			    if (at >= bytes.size() || at >= stallAt) {
				    return -1;
			    }
			    return (unsigned char)bytes[at++];
		    },
		    [&] { return clock; },
		    [&] {
			    yields++;
			    clock += 1;  // vTaskDelay(1): one tick of the 1 kHz FreeRTOS clock
		    });
	}
};

}  // namespace

int main()
{
	char out[16];

	// A cancelled request answers immediately: no byte read, no wait, no time spent. Before the fix
	// this was 8000 ms of read() returning -1 in a loop that never yielded.
	{
		Fake f;
		f.bytes = "{\"tokens\":[]}";
		f.allowed = false;
		assert(f.run(out, 1, 8000) == 0);
		assert(f.reads == 0 && f.yields == 0 && f.clock == 0);
	}

	// Bytes that are there are read without waiting.
	{
		Fake f;
		f.bytes = "abc";
		assert(f.run(out, 3, 8000) == 3);
		assert(memcmp(out, "abc", 3) == 0);
		assert(f.yields == 0);
	}

	// A body that stalls yields on every empty poll and gives up after the timeout, with the
	// bytes it did get.
	{
		Fake f;
		f.bytes = "abcdef";
		f.stallAt = 2;
		assert(f.run(out, 6, 8000) == 2);
		assert(f.clock == 8000);
		assert(f.yields == 8000);  // one yield per empty poll, so the idle task always runs
		assert(f.reads == 2 + 8001);
	}

	// Cancelled partway through a stall: returns on the next check, not at the timeout.
	{
		Fake f;
		f.bytes = "abcdef";
		f.stallAt = 1;
		int polls = 0;
		const size_t got = anchor_body::readBounded(
		    out, 6, 8000, [&] { return f.allowed; },
		    [&]() -> int {
			    if (f.at < f.stallAt) {
				    return (unsigned char)f.bytes[f.at++];
			    }
			    if (++polls == 50) {
				    f.allowed = false;  // the loop task cancels, as closeDetail does
			    }
			    return -1;
		    },
		    [&] { return f.clock; }, [&] { f.clock++; });
		assert(got == 1);
		assert(f.clock <= 50);
	}

	// The timeout is per byte, like Stream::readBytes: a trickle that never pauses for the whole
	// timeout is read through, and the absolute body budget (in allowed()) is what bounds it.
	{
		Fake f;
		uint32_t nextByteAt = 0;
		size_t delivered = 0;
		const size_t got = anchor_body::readBounded(
		    out, 4, 100, [] { return true; },
		    [&]() -> int {
			    if (f.clock < nextByteAt) {
				    return -1;
			    }
			    nextByteAt = f.clock + 90;
			    delivered++;
			    return 'x';
		    },
		    [&] { return f.clock; }, [&] { f.clock++; });
		assert(got == 4 && delivered == 4);
		assert(f.clock >= 270);  // past one timeout in total, never past it between two bytes
	}

	// The clock wrapping during a wait is still a wait of the right length.
	{
		Fake f;
		f.clock = UINT32_MAX - 10;
		f.bytes = "";
		assert(f.run(out, 1, 100) == 0);
		assert(f.yields == 100);
	}
	return 0;
}
