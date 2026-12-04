import assert from "node:assert/strict";
import { describe, test } from "node:test";
import {
  type BuiltImages,
  candidatePorts,
  esptoolDialect,
  esptoolWord,
  type FlashIo,
  type FlashOptions,
  type FlashTarget,
  flashUnit,
  parseIdentity,
  parseLsof,
  selectedOtaSlot,
  selectPort,
} from "./device-flash.ts";

// What esptool prints for `flash-id`, trimmed to the lines that matter, in both dialects the
// toolchains ship: 5.x with Arduino's core and 4.x with PlatformIO's tool-esptoolpy.
const ESPTOOL5_WAVESHARE = `esptool v5.3.1
Connected to ESP32-S3 on /dev/cu.usbmodem2101:
Chip type:          ESP32-S3 (QFN56) (revision v0.2)
Features:           Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded PSRAM 8MB (AP_3v3)
Crystal frequency:  40MHz
USB mode:           USB-Serial/JTAG
MAC:                28:84:85:3A:D3:F0

Flash Memory Information:
=========================
Manufacturer: c8
Device: 4018
Detected flash size: 16MB
Flash voltage set by eFuse: 3.3V

Hard resetting via RTS pin...
`;

const ESPTOOL4_CARDPUTER = `esptool.py v4.9.0
Serial port /dev/ttyACM0
Connecting...
Chip is ESP32-S3 (QFN56) (revision v0.2)
Features: WiFi, BLE, Embedded Flash 8MB (GD)
Crystal is 40MHz
MAC: 10:20:ba:76:2e:80
Uploading stub...
Manufacturer: c8
Device: 4017
Detected flash size: 8MB
Hard resetting via RTS pin...
`;

const CARDPUTER_MAC = "10:20:ba:76:2e:80";

/** A binary ESP-IDF partition table. `app0` deliberately sits somewhere other than 0x10000. */
function table(entries: Array<[string, number, number, number, number]>): Buffer {
  const out = Buffer.alloc(0xc00, 0xff);
  entries.forEach(([label, type, subtype, offset, size], index) => {
    const at = index * 32;
    out.writeUInt16LE(0x50aa, at);
    out[at + 2] = type;
    out[at + 3] = subtype;
    out.writeUInt32LE(offset, at + 4);
    out.writeUInt32LE(size, at + 8);
    out.fill(0, at + 12, at + 28);
    out.write(label, at + 12, "latin1");
    out.writeUInt32LE(0, at + 28);
  });
  return out;
}

const BUILD_TABLE = table([
  ["nvs", 1, 2, 0x9000, 0x5000],
  ["otadata", 1, 0, 0xe000, 0x2000],
  ["app0", 0, 0x10, 0x20000, 0x300000],
  ["app1", 0, 0x11, 0x320000, 0x300000],
]);

/** An otadata partition whose first record holds `seq` with the CRC ESP-IDF writes for it. */
function otadata(seq?: number): Buffer {
  const out = Buffer.alloc(0x2000, 0xff);
  if (seq === undefined) return out;
  // CRC32 values as ESP-IDF stores them beside ota_seq 1 and 2, read from real otadata dumps.
  const crc: Record<number, number> = { 1: 0x4743989a, 2: 0x55f63774 };
  out.writeUInt32LE(seq, 0);
  out.writeUInt32LE(crc[seq] as number, 28);
  return out;
}

const IMAGES: BuiltImages = {
  app: "/build/app.bin",
  bootloader: "/build/bootloader.bin",
  partitions: "/build/partitions.bin",
  bootApp0: "/build/boot_app0.bin",
  merged: "/build/flash/full.bin",
};

interface Fake {
  io: FlashIo;
  calls: string[];
  writes: Array<Array<[number, string]>>;
  merges: Array<Array<[number, string]>>;
  logs: string[];
  builds: number;
}

function fake(overrides: {
  dev?: string[];
  ident?: string;
  holders?: number[];
  deviceTable?: Buffer;
  otadata?: Buffer;
  platform?: NodeJS.Platform;
}): Fake {
  const state: Fake = { calls: [], writes: [], merges: [], logs: [], builds: 0, io: undefined as never };
  state.io = {
    platform: overrides.platform ?? "darwin",
    listDev: () => overrides.dev ?? ["cu.usbmodem101", "tty.usbmodem101", "cu.Bluetooth-Incoming-Port"],
    exists: (path) => path.startsWith("/dev/"),
    holders: () => overrides.holders ?? [],
    identify: (port) => {
      state.calls.push(`identify ${port}`);
      return overrides.ident ?? ESPTOOL4_CARDPUTER;
    },
    readFlash: (_port, offset) => {
      state.calls.push(`read 0x${offset.toString(16)}`);
      if (offset === 0x8000) return overrides.deviceTable ?? BUILD_TABLE;
      if (offset === 0xe000) return overrides.otadata ?? otadata();
      throw new Error(`unexpected read at ${offset}`);
    },
    merge: (_output, segments) => {
      state.merges.push(segments);
    },
    write: (_port, segments) => {
      state.writes.push(segments);
    },
    describeWrite: (port, segments) => `esptool --port ${port} write-flash ${segments.flat().join(" ")}`,
    readFile: (path) => (path === IMAGES.partitions ? BUILD_TABLE : Buffer.alloc(1000)),
    log: (line) => {
      state.logs.push(line);
    },
  };
  return state;
}

function run(target: FlashTarget, options: Partial<FlashOptions>, state: Fake) {
  return flashUnit(
    target,
    { dryRun: false, full: false, ...options },
    () => {
      state.builds++;
      return IMAGES;
    },
    state.io,
  );
}

describe("port discovery", () => {
  test("finds native-USB ESP32-S3 ports by platform and ignores the rest", () => {
    const dev = ["cu.usbmodem2101", "tty.usbmodem2101", "cu.usbmodem101", "ttyACM0", "ttyUSB0", "ttyS0"];
    assert.deepEqual(candidatePorts("darwin", dev), ["/dev/cu.usbmodem101", "/dev/cu.usbmodem2101"]);
    assert.deepEqual(candidatePorts("linux", dev), ["/dev/ttyACM0"]);
  });

  test("with nothing attached, says how to get the unit to appear", () => {
    assert.throws(
      () => selectPort("cardputer", "darwin", [], undefined, () => false),
      (error: Error) =>
        error.message.includes("/dev/cu.usbmodem*") &&
        error.message.includes("carries data") &&
        error.message.includes("G0"),
    );
    assert.throws(
      () => selectPort("esp32", "linux", [], undefined, () => false),
      /\/dev\/ttyACM\*[\s\S]*BOOT/,
    );
  });

  test("with several attached, lists them and requires --port", () => {
    const ports = ["/dev/cu.usbmodem101", "/dev/cu.usbmodem2101"];
    assert.throws(
      () => selectPort("esp32", "darwin", ports, undefined, () => true),
      (error: Error) =>
        error.message.includes("/dev/cu.usbmodem101") &&
        error.message.includes("/dev/cu.usbmodem2101") &&
        error.message.includes("--port"),
    );
    assert.equal(
      selectPort("esp32", "darwin", ports, "/dev/cu.usbmodem2101", () => true),
      "/dev/cu.usbmodem2101",
    );
    assert.throws(() => selectPort("esp32", "darwin", ports, "/dev/cu.gone", () => false), /does not exist/);
  });

  test("reads lsof's PID list, empty when the port is free", () => {
    assert.deepEqual(parseLsof("4120\n977\n"), [4120, 977]);
    assert.deepEqual(parseLsof(""), []);
  });
});

describe("chip identity", () => {
  test("reads MAC and flash size from esptool 4 and 5", () => {
    assert.deepEqual(parseIdentity(ESPTOOL5_WAVESHARE), {
      chip: "ESP32-S3 (QFN56) (revision v0.2)",
      mac: "28:84:85:3a:d3:f0",
      flashSize: "16MB",
    });
    assert.deepEqual(parseIdentity(ESPTOOL4_CARDPUTER), {
      chip: "ESP32-S3 (QFN56) (revision v0.2)",
      mac: CARDPUTER_MAC,
      flashSize: "8MB",
    });
  });

  test("picks the command names each esptool understands", () => {
    assert.equal(esptoolDialect("esptool v5.3.1\n5.3.1\n"), "v5");
    assert.equal(esptoolDialect("esptool.py v4.9.0\n4.9.0\n"), "v4");
    assert.equal(esptoolWord("v4", "write-flash"), "write_flash");
    assert.equal(esptoolWord("v4", "hard-reset"), "hard_reset");
    assert.equal(esptoolWord("v5", "write-flash"), "write-flash");
    // esptool 4 rejected "_o" as a merge_bin address when every dash was swapped.
    for (const unchanged of ["-o", "--baud", "--after", "--chip", "921600", "esp32s3"]) {
      assert.equal(esptoolWord("v4", unchanged), unchanged);
    }
  });
});

describe("flashing a unit", () => {
  test("never writes a Waveshare image to a Cardputer, or the reverse, and builds nothing first", () => {
    const toCardputer = fake({ ident: ESPTOOL5_WAVESHARE });
    assert.throws(
      () => run("cardputer", {}, toCardputer),
      /16MB of flash, but cardputer units have 8MB[\s\S]*flash esp32/,
    );
    const toEsp32 = fake({ ident: ESPTOOL4_CARDPUTER });
    assert.throws(
      () => run("esp32", {}, toEsp32),
      /8MB of flash, but esp32 units have 16MB[\s\S]*flash cardputer/,
    );
    for (const state of [toCardputer, toEsp32]) {
      assert.equal(state.builds, 0);
      assert.deepEqual(state.writes, []);
    }
  });

  test("refuses a unit whose MAC is not the one asked for", () => {
    const state = fake({});
    assert.throws(() => run("cardputer", { expectMac: "10:20:ba:00:00:01" }, state), /not the expected/);
    assert.deepEqual(state.writes, []);
    assert.doesNotThrow(() => run("cardputer", { expectMac: CARDPUTER_MAC.toUpperCase() }, fake({})));
  });

  test("refuses a port another process has open, before talking to the chip", () => {
    const state = fake({ holders: [4120] });
    assert.throws(() => run("cardputer", {}, state), /open in process 4120/);
    assert.deepEqual(state.calls, []);
    assert.deepEqual(state.writes, []);
  });

  test("an unreadable chip names the replug and the boot button", () => {
    const state = fake({
      ident: "A fatal error occurred: Failed to connect to ESP32-S3: No serial data received.",
    });
    assert.throws(() => run("cardputer", {}, state), /Unplug the unit[\s\S]*G0/);
    assert.deepEqual(state.writes, []);
  });

  test("writes only the app, at the offset the build's partition table gives", () => {
    const state = fake({});
    const result = run("cardputer", {}, state);
    assert.equal(result.written, true);
    assert.deepEqual(state.writes, [[[0x20000, IMAGES.app]]]);
    assert.deepEqual(state.merges, []);
    assert.deepEqual(state.calls, ["identify /dev/cu.usbmodem101", "read 0x8000", "read 0xe000"]);
  });

  test("a dry run checks everything and writes nothing", () => {
    const state = fake({});
    const result = run("cardputer", { dryRun: true }, state);
    assert.equal(result.written, false);
    assert.deepEqual(state.writes, []);
    assert.ok(state.logs.some((line) => line.includes("write-flash 131072 /build/app.bin")));
  });

  test("refuses an app-only write to a unit laid out differently", () => {
    const other = table([
      ["nvs", 1, 2, 0x9000, 0x6000],
      ["factory", 0, 0x00, 0x10000, 0x100000],
    ]);
    const state = fake({ deviceTable: other });
    assert.throws(() => run("cardputer", {}, state), /partition table differs[\s\S]*--full/);
    assert.deepEqual(state.writes, []);
  });

  test("refuses an app-only write when the unit boots the other OTA slot", () => {
    assert.throws(() => run("cardputer", {}, fake({ otadata: otadata(2) })), /boots app1[\s\S]*--full/);
    assert.doesNotThrow(() => run("cardputer", {}, fake({ otadata: otadata(1) })));
    const corrupt = otadata(2);
    corrupt.writeUInt32LE(0xdeadbeef, 28);
    assert.equal(selectedOtaSlot(corrupt, 2), undefined, "a record with a bad CRC is ignored");
  });

  test("--full writes bootloader, table, OTA selection and app as one image from 0x0", () => {
    const state = fake({ deviceTable: Buffer.alloc(0xc00, 0xff), otadata: otadata(2) });
    run("cardputer", { full: true }, state);
    assert.deepEqual(state.merges, [
      [
        [0x0, IMAGES.bootloader],
        [0x8000, IMAGES.partitions],
        [0xe000, IMAGES.bootApp0],
        [0x20000, IMAGES.app],
      ],
    ]);
    assert.deepEqual(state.writes, [[[0x0, IMAGES.merged]]]);
    assert.ok(
      !state.calls.some((call) => call.startsWith("read")),
      "a full write does not depend on the old layout",
    );
  });

  test("refuses an image larger than the app partition", () => {
    const state = fake({});
    state.io.readFile = (path) => (path === IMAGES.partitions ? BUILD_TABLE : Buffer.alloc(0x300001));
    assert.throws(() => run("cardputer", {}, state), /holds 3145728/);
    assert.deepEqual(state.writes, []);
  });
});
