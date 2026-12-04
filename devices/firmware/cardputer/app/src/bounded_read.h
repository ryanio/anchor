#pragma once

#include <stddef.h>
#include <stdint.h>

// The wait loop behind every byte of an OpenSea response body, kept free of platform types so the
// host test in app/host/bounded_read.cpp runs this exact code rather than a model of it.
//
// It exists because Arduino's own loop rebooted the unit. ArduinoJson reads a Stream through
// `readBytes`, and `Stream::readBytes` waits for each byte in `Stream::timedRead`, which calls
// `read()` in a tight loop until a byte arrives or the stream timeout (8 s here) runs out. It never
// yields. The fetch worker runs at priority 1 on core 0, and the pinned sdkconfig has the task
// watchdog watching core 0's idle task with a 5 s panic (CONFIG_ESP_TASK_WDT_PANIC=y,
// CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=y). So two ordinary events reset the unit:
//
//   - closing a token before its holders arrived. `cancelRequest` makes `BoundedBodyStream::read`
//     answer -1 at once, forever, and timedRead spun on that for 8 s;
//   - a body that stalls mid-stream for more than 5 s, which a phone hotspot does.
//
// This loop answers both: it returns the moment the request is no longer allowed, and it gives the
// CPU back for a tick every time it has to wait for a byte.
namespace anchor_body {

// Reads up to `length` bytes into `buffer` and returns how many arrived.
//
//   allowed()  false once the request is cancelled, past its body budget or over its byte cap.
//              Checked before every byte, so a cancel costs at most one more call.
//   readOne()  one byte, or a negative number when none is waiting right now.
//   now()      milliseconds, wrap safe by unsigned subtraction.
//   yield()    give the CPU away while waiting. vTaskDelay(1) on the unit.
//
// Stops early when no byte has arrived for `timeoutMs`, the per byte timeout Stream::readBytes has.
// The request's absolute body budget, inside allowed(), is what bounds the whole read.
template <typename Allowed, typename ReadOne, typename Now, typename Yield>
size_t readBounded(char *buffer, size_t length, uint32_t timeoutMs, Allowed allowed,
                   ReadOne readOne, Now now, Yield yield)
{
	size_t count = 0;
	uint32_t waitingSince = now();
	while (count < length) {
		if (!allowed()) {
			break;
		}
		const int byte = readOne();
		if (byte >= 0) {
			buffer[count++] = (char)byte;
			waitingSince = now();
			continue;
		}
		if ((uint32_t)(now() - waitingSince) >= timeoutMs) {
			break;
		}
		yield();
	}
	return count;
}

}  // namespace anchor_body
