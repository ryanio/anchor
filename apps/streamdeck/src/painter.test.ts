/**
 * The lock gate on the paint path, asserted on what reaches the device.
 *
 * A single frame painted while the session is locked puts a portfolio back on the desk. These tests
 * drive the real `Painter` against a device that records every call made to it, in order.
 */

import assert from "node:assert/strict";
import { describe, test } from "node:test";
import { Painter } from "./painter.ts";
import { keySlot } from "./panel.ts";
import type { AnchorDevice, DeviceCapabilities, DeviceInput, Frame } from "./types.ts";

const frame: Frame = new Map([
  [keySlot(0), { kind: "tile", emphasis: "ground", label: "$12,480", meter: 0.6 }],
]);

type Call = "paint" | "blank" | "unblank" | "brightness";

/** Records each call. A paint finishes a turn of the event loop later, as a rasterising adapter's does. */
class RecordingDevice implements AnchorDevice {
  readonly id = "recording";
  readonly capabilities: DeviceCapabilities = { slots: [], inputs: ["tap"] };
  readonly calls: Call[] = [];
  #input: ((input: DeviceInput) => void) | null = null;

  async paint(_frame: Frame): Promise<void> {
    await new Promise((resolve) => setImmediate(resolve));
    this.calls.push("paint");
  }

  async setBrightness(_percent: number): Promise<void> {
    this.calls.push("brightness");
  }

  async setBlanked(blanked: boolean): Promise<void> {
    this.calls.push(blanked ? "blank" : "unblank");
  }

  onInput(handler: (input: DeviceInput) => void): void {
    this.#input = handler;
  }

  touch(): void {
    this.#input?.({ kind: "tap", slot: keySlot(0), x: 30, y: 40 });
  }

  async close(): Promise<void> {}
}

function rig(device: () => AnchorDevice): Painter {
  return new Painter(
    device,
    async () => frame,
    (error) => assert.fail(String(error)),
  );
}

describe("a locked session", () => {
  test("gets no frame from a poll, an event or a key press, and one frame on unlock", async () => {
    const device = new RecordingDevice();
    const painter = rig(() => device);
    await painter.repaint();
    device.calls.length = 0;
    await painter.setBlanked(true);
    assert.deepEqual(device.calls, ["blank"]);
    device.calls.length = 0;

    // What the daemon's callers do: a service poll's partial result and a Hyprland event each ask
    // for a repaint, and so does a touch, through the handler `cli.ts` attaches to the device.
    const pending: Promise<void>[] = [];
    device.onInput(() => pending.push(painter.repaint()));
    await painter.repaint();
    await painter.repaint();
    device.touch();
    assert.equal(pending.length, 1, "the touch reached the handler");
    await Promise.all(pending);
    assert.deepEqual(device.calls, [], "nothing may reach a locked panel");

    // The control: the same rig does see a frame, once, as soon as the session unlocks.
    await painter.setBlanked(false);
    assert.deepEqual(device.calls, ["unblank", "paint"]);
  });

  test("a frame already on the wire when the session locks lands before the blank, not after it", async () => {
    const device = new RecordingDevice();
    const painter = rig(() => device);
    const painting = painter.repaint();
    // Let the frame compose and the device start painting it, then lock.
    await new Promise((resolve) => setImmediate(resolve));
    await painter.setBlanked(true);
    await painting;

    assert.ok(device.calls.includes("paint"), "the frame was already under way");
    assert.equal(device.calls.at(-1), "blank", "the panel must end dark");
  });
});

describe("a device that reconnects while the session is locked", () => {
  test("is sent BLANK after its brightness, once, and no frame", async () => {
    let current = new RecordingDevice();
    const painter = rig(() => current);
    await painter.setBlanked(true);

    // What `reconnect` in cli.ts does with the fresh device: set its brightness, then ask for a
    // repaint. The old device was blanked; this one has only just booted and knows nothing of it.
    current = new RecordingDevice();
    await current.setBrightness(80);
    await painter.repaint();
    assert.deepEqual(current.calls, ["brightness", "blank"]);

    // The tick keeps asking every second. One BLANK is enough, and still no frame.
    await painter.repaint();
    assert.deepEqual(current.calls, ["brightness", "blank"]);
  });
});
