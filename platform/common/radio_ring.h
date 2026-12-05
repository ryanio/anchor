#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// A fixed ring of received datagrams, for a radio whose receive callback runs on another task.
//
// ESP-NOW calls its receive callback from the Wi-Fi task, on the other core from the Arduino loop on
// an ESP32-S3. The callback must not draw, allocate, or take a lock the UI holds, so it only copies
// the frame in here and returns; the loop pops frames when it is ready. One producer and one consumer,
// so two atomic indices are the whole synchronisation, with no lock and no heap.
//
// A full ring drops the newest frame and counts it rather than overwriting the oldest one: the
// consumer may be holding a pointer into the oldest slot's neighbour, and a protocol built for a
// lossy radio already copes with one more lost frame. Nothing here knows what the bytes mean.
namespace radio_ring {

constexpr size_t ADDRESS_LEN = 6;

template <size_t MaxLen>
struct Frame {
	uint8_t from[ADDRESS_LEN] = {0, 0, 0, 0, 0, 0};
	uint8_t data[MaxLen] = {};
	size_t len = 0;
};

template <size_t Capacity, size_t MaxLen>
class Ring {
	static_assert(Capacity >= 2 && Capacity <= 255, "a ring needs at least two slots, and fits a byte");

public:
	// Producer side. False when the frame is empty, too long, or the ring is full.
	bool push(const uint8_t *from, const uint8_t *data, size_t len)
	{
		if (data == nullptr || len == 0 || len > MaxLen) {
			rejected_.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		const uint8_t head = head_.load(std::memory_order_relaxed);
		const uint8_t next = (uint8_t)((head + 1) % Capacity);
		if (next == tail_.load(std::memory_order_acquire)) {
			dropped_.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		Frame<MaxLen> &slot = slots_[head];
		if (from != nullptr) {
			memcpy(slot.from, from, ADDRESS_LEN);
		} else {
			memset(slot.from, 0, ADDRESS_LEN);
		}
		memcpy(slot.data, data, len);
		slot.len = len;
		head_.store(next, std::memory_order_release);
		return true;
	}

	// Consumer side. False when there is nothing waiting.
	bool pop(Frame<MaxLen> &out)
	{
		const uint8_t tail = tail_.load(std::memory_order_relaxed);
		if (tail == head_.load(std::memory_order_acquire)) {
			return false;
		}
		out = slots_[tail];
		tail_.store((uint8_t)((tail + 1) % Capacity), std::memory_order_release);
		return true;
	}

	// Consumer side: forget everything waiting.
	void clear()
	{
		tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
	}

	uint32_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
	uint32_t rejected() const { return rejected_.load(std::memory_order_relaxed); }

	// Frames the ring can hold at once: one slot is always empty, which is how full differs from empty.
	static constexpr size_t usable() { return Capacity - 1; }

private:
	Frame<MaxLen> slots_[Capacity];
	std::atomic<uint8_t> head_{0};
	std::atomic<uint8_t> tail_{0};
	std::atomic<uint32_t> dropped_{0};
	std::atomic<uint32_t> rejected_{0};
};

}  // namespace radio_ring
