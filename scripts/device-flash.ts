// Writing a built image to a Cardputer ADV or a Waveshare ESP32-S3-Touch-AMOLED-1.8 over USB.
//
// Both boards enumerate as the same Espressif USB JTAG/serial device (303a:1001), so a port name says
// which chip family is attached and never which board. Everything here exists so the wrong board, a
// unit someone else is reading, or a unit booting a different slot is refused before a byte is
// written. The esptool calls are behind `FlashIo` so the decisions can be tested without hardware.

import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync, readlinkSync, statSync } from "node:fs";
import { join } from "node:path";
import { crc32 } from "node:zlib";

export type FlashTarget = "cardputer" | "esp32";

/** Flash each board is built for. A Cardputer ADV is an ESP32-S3FN8; the Waveshare V2 is N16R8. */
export const FLASH_SIZE: Record<FlashTarget, string> = { cardputer: "8MB", esp32: "16MB" };

/** How to force each board into the ROM download mode, for messages and docs. */
export const BOOT_BUTTON: Record<FlashTarget, string> = {
  cardputer: "G0 (the button on the side)",
  esp32: "BOOT",
};

// The ESP32-S3 ROM loads the second-stage bootloader from 0x0, and both builds keep ESP-IDF's
// default partition-table offset. Neither is in the partition table itself; everything after it is
// read from the build's own table rather than assumed.
export const BOOTLOADER_OFFSET = 0x0;
export const PARTITION_TABLE_OFFSET = 0x8000;
export const PARTITION_TABLE_SIZE = 0xc00;

export interface FlashOptions {
  port?: string;
  expectMac?: string;
  dryRun: boolean;
  full: boolean;
}

export function normalizeMac(value: string): string {
  const mac = value.trim().toLowerCase().replaceAll("-", ":");
  if (!/^[0-9a-f]{2}(:[0-9a-f]{2}){5}$/.test(mac)) {
    throw new Error(`--expect-mac wants a full MAC like 28:84:85:3a:d3:f0, got ${JSON.stringify(value)}`);
  }
  return mac;
}

// ---------------------------------------------------------------------------------------------------
// Ports

/** Serial devices a native-USB ESP32-S3 appears as, given the names in /dev. */
export function candidatePorts(platform: NodeJS.Platform, devEntries: string[]): string[] {
  const pattern = platform === "darwin" ? /^cu\.usbmodem/ : platform === "linux" ? /^ttyACM\d+$/ : null;
  if (!pattern) return [];
  return devEntries
    .filter((name) => pattern.test(name))
    .sort()
    .map((name) => `/dev/${name}`);
}

export function portPattern(platform: NodeJS.Platform): string {
  return platform === "darwin" ? "/dev/cu.usbmodem*" : "/dev/ttyACM*";
}

export function selectPort(
  target: FlashTarget,
  platform: NodeJS.Platform,
  candidates: string[],
  requested: string | undefined,
  exists: (path: string) => boolean,
): string {
  if (requested) {
    if (!exists(requested)) {
      throw new Error(
        `${requested} does not exist. Attached units: ${candidates.length ? candidates.join(", ") : "none"}.`,
      );
    }
    return requested;
  }
  if (platform !== "darwin" && platform !== "linux") {
    throw new Error(`Port discovery supports macOS and Linux; pass --port on ${platform}.`);
  }
  if (candidates.length === 0) {
    throw new Error(
      [
        `No unit found: nothing matches ${portPattern(platform)}.`,
        "Plug the unit in with a USB-C cable that carries data (some charge-only cables do not).",
        `If it still does not appear, hold ${BOOT_BUTTON[target]} while plugging it in to start the`,
        "ROM download mode, then run this again.",
      ].join("\n"),
    );
  }
  if (candidates.length > 1) {
    throw new Error(
      [
        `Several units are attached, and a Cardputer and a Waveshare display look identical on USB:`,
        ...candidates.map((port) => `  ${port}`),
        "Pick one with --port <path>. Unplug the others if you are not sure which is which.",
      ].join("\n"),
    );
  }
  return candidates[0] as string;
}

/** PIDs from `lsof -t <port>`. lsof prints nothing when the port is free. */
export function parseLsof(output: string): number[] {
  return output
    .split(/\s+/)
    .filter((part) => /^\d+$/.test(part))
    .map(Number);
}

/** PIDs holding `port` open, from /proc on Linux, where lsof is often not installed. */
export function procHolders(port: string, procRoot = "/proc"): number[] {
  const holders: number[] = [];
  let pids: string[];
  try {
    pids = readdirSync(procRoot).filter((name) => /^\d+$/.test(name));
  } catch {
    return holders;
  }
  for (const pid of pids) {
    let fds: string[];
    try {
      fds = readdirSync(join(procRoot, pid, "fd"));
    } catch {
      continue; // another user's process, or one that exited
    }
    for (const fd of fds) {
      try {
        if (readlinkSync(join(procRoot, pid, "fd", fd)) === port) {
          holders.push(Number(pid));
          break;
        }
      } catch {
        // fd closed between the listing and the read
      }
    }
  }
  return holders;
}

// ---------------------------------------------------------------------------------------------------
// Chip identity

export interface ChipIdentity {
  chip: string | undefined;
  mac: string;
  flashSize: string;
}

/** Reads `esptool flash-id` output. Handles esptool 4 ("Chip is") and 5 ("Chip type:"). */
export function parseIdentity(output: string): ChipIdentity {
  const mac = /^MAC:\s*([0-9a-fA-F]{2}(?::[0-9a-fA-F]{2}){5})\s*$/m.exec(output)?.[1];
  const flashSize = /^Detected flash size:\s*(\S+)/m.exec(output)?.[1];
  const chip = /^(?:Chip type:|Chip is)\s*(.+?)\s*$/m.exec(output)?.[1];
  if (!mac || !flashSize) {
    throw new Error("esptool answered but its output had no MAC or flash size; nothing was written");
  }
  return { chip, mac: mac.toLowerCase(), flashSize };
}

export function checkIdentity(target: FlashTarget, identity: ChipIdentity, expectMac?: string): void {
  if (identity.flashSize !== FLASH_SIZE[target]) {
    const other = (Object.keys(FLASH_SIZE) as FlashTarget[]).find(
      (name) => FLASH_SIZE[name] === identity.flashSize,
    );
    throw new Error(
      [
        `This unit has ${identity.flashSize} of flash, but ${target} units have ${FLASH_SIZE[target]}. Nothing was written.`,
        other ? `It looks like a ${other}: run 'node scripts/device.ts flash ${other}' instead.` : "",
      ]
        .filter(Boolean)
        .join("\n"),
    );
  }
  if (expectMac && identity.mac !== normalizeMac(expectMac)) {
    throw new Error(
      `This unit's MAC is ${identity.mac}, not the expected ${expectMac}. Nothing was written.`,
    );
  }
}

// ---------------------------------------------------------------------------------------------------
// Partition table and OTA selection

export interface Partition {
  label: string;
  type: number;
  subtype: number;
  offset: number;
  size: number;
}

const PARTITION_MAGIC = 0x50aa;
const TYPE_APP = 0x00;
const TYPE_DATA = 0x01;
const SUBTYPE_FACTORY = 0x00;
const SUBTYPE_OTA_0 = 0x10;
const SUBTYPE_OTADATA = 0x00;

/** Parses an ESP-IDF binary partition table: 32-byte entries until the first non-entry. */
export function parsePartitionTable(table: Buffer): Partition[] {
  const partitions: Partition[] = [];
  for (let at = 0; at + 32 <= table.length; at += 32) {
    if (table.readUInt16LE(at) !== PARTITION_MAGIC) break;
    partitions.push({
      type: table[at + 2] as number,
      subtype: table[at + 3] as number,
      offset: table.readUInt32LE(at + 4),
      size: table.readUInt32LE(at + 8),
      label: table
        .subarray(at + 12, at + 28)
        .toString("latin1")
        .replace(/\0.*$/s, ""),
    });
  }
  if (partitions.length === 0) throw new Error("The build's partition table has no entries");
  return partitions;
}

/** The app partition the bootloader starts when no OTA selection says otherwise. */
export function bootApp(partitions: Partition[]): Partition {
  const apps = partitions.filter((part) => part.type === TYPE_APP);
  const app =
    apps.find((part) => part.subtype === SUBTYPE_FACTORY) ??
    apps.find((part) => part.subtype === SUBTYPE_OTA_0);
  if (!app) throw new Error("The build's partition table has no factory or ota_0 app partition");
  return app;
}

export function otaData(partitions: Partition[]): Partition | undefined {
  return partitions.find((part) => part.type === TYPE_DATA && part.subtype === SUBTYPE_OTADATA);
}

/**
 * The OTA slot `otadata` selects, as an index into the ota_N apps, or undefined when neither record
 * is valid (a fresh unit), in which case the bootloader starts `bootApp`. Mirrors ESP-IDF: two
 * records a sector apart, each `ota_seq` guarded by a CRC32 of its four bytes, the highest valid
 * sequence wins and selects slot `(seq - 1) % count`.
 */
export function selectedOtaSlot(otadata: Buffer, otaAppCount: number): number | undefined {
  let best: number | undefined;
  for (const at of [0, 0x1000]) {
    if (at + 32 > otadata.length) continue;
    const seq = otadata.readUInt32LE(at);
    const state = otadata.readUInt32LE(at + 24);
    const crc = otadata.readUInt32LE(at + 28);
    if (seq === 0xffffffff || seq === 0) continue;
    if (state === 3 || state === 4) continue; // ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED
    if (crc32(otadata.subarray(at, at + 4), 0xffffffff) !== crc) continue;
    if (best === undefined || seq > best) best = seq;
  }
  if (best === undefined || otaAppCount === 0) return undefined;
  return (best - 1) % otaAppCount;
}

// ---------------------------------------------------------------------------------------------------
// esptool

export type EsptoolDialect = "v4" | "v5";

/** esptool 5 renamed its commands and options to dashes; 4 only knows underscores. */
export function esptoolDialect(versionOutput: string): EsptoolDialect {
  const major = Number(/v?(\d+)\.\d+/.exec(versionOutput)?.[1]);
  if (!Number.isFinite(major)) throw new Error(`Could not read an esptool version from ${versionOutput}`);
  return major >= 5 ? "v5" : "v4";
}

// The commands and option values this script uses that esptool 5 renamed. Everything else, options
// such as `--baud` and `-o` included, is spelled the same in both and must pass through untouched.
const RENAMED_IN_ESPTOOL5 = new Set(["flash-id", "read-flash", "write-flash", "merge-bin", "hard-reset"]);

export function esptoolWord(dialect: EsptoolDialect, word: string): string {
  const dashed = word.replaceAll("_", "-");
  if (!RENAMED_IN_ESPTOOL5.has(dashed)) return word;
  return dialect === "v5" ? dashed : dashed.replaceAll("-", "_");
}

/** Every esptool under a directory of version-named subdirectories, newest first. */
function versionedEsptools(directory: string, binary: string): string[] {
  if (!existsSync(directory)) return [];
  const numeric = (version: string) => version.split(/[.-]/).map((part) => Number.parseInt(part, 10) || 0);
  return readdirSync(directory)
    .filter((version) => existsSync(join(directory, version, binary)))
    .sort((left, right) => {
      const a = numeric(left);
      const b = numeric(right);
      for (let i = 0; i < Math.max(a.length, b.length); i++) {
        const diff = (b[i] ?? 0) - (a[i] ?? 0);
        if (diff !== 0) return diff;
      }
      return 0;
    })
    .map((version) => join(directory, version, binary));
}

export interface EsptoolLocation {
  /** The program to run. */
  command: string;
  /** Arguments that come before esptool's own, such as the script path for a Python esptool. */
  prefix: string[];
}

/**
 * The esptool that ships inside the pinned toolchain, found by directory rather than by version so
 * a core bump does not break flashing: Arduino's standalone esptool first (no Python needed), then
 * PlatformIO's tool-esptoolpy run with PlatformIO's own interpreter.
 */
export function findEsptool(
  arduinoData: string,
  platformioCore: string,
  platformioPython: string | undefined,
): EsptoolLocation | undefined {
  const override = process.env.ANCHOR_ESPTOOL;
  if (override) return { command: override, prefix: [] };
  const arduino = versionedEsptools(join(arduinoData, "packages", "esp32", "tools", "esptool_py"), "esptool");
  if (arduino[0]) return { command: arduino[0], prefix: [] };
  const script = join(platformioCore, "packages", "tool-esptoolpy", "esptool.py");
  if (platformioPython && existsSync(script)) return { command: platformioPython, prefix: [script] };
  return undefined;
}

// ---------------------------------------------------------------------------------------------------
// The flash itself

export interface BuiltImages {
  app: string;
  bootloader: string;
  partitions: string;
  /** The initial otadata image, which selects the first OTA slot. */
  bootApp0: string;
  /** Where a merged image for `--full` is written. */
  merged: string;
}

export interface FlashIo {
  platform: NodeJS.Platform;
  listDev(): string[];
  exists(path: string): boolean;
  holders(port: string): number[];
  identify(port: string): string;
  readFlash(port: string, offset: number, size: number): Buffer;
  merge(output: string, segments: Array<[number, string]>): void;
  write(port: string, segments: Array<[number, string]>): void;
  /** The command `write` would run, for a dry run. */
  describeWrite(port: string, segments: Array<[number, string]>): string;
  readFile(path: string): Buffer;
  log(line: string): void;
}

export interface FlashResult {
  port: string;
  identity: ChipIdentity;
  segments: Array<[number, string]>;
  written: boolean;
}

const hex = (value: number) => `0x${value.toString(16)}`;

/** What a whole-unit image holds, at the offsets the build's partition table gives. */
export function fullImageSegments(partitions: Partition[], images: BuiltImages): Array<[number, string]> {
  const segments: Array<[number, string]> = [
    [BOOTLOADER_OFFSET, images.bootloader],
    [PARTITION_TABLE_OFFSET, images.partitions],
  ];
  const ota = otaData(partitions);
  if (ota) segments.push([ota.offset, images.bootApp0]);
  segments.push([bootApp(partitions).offset, images.app]);
  return segments;
}

function refuseHeldPort(port: string, io: FlashIo): void {
  const holders = io.holders(port);
  if (holders.length > 0) {
    throw new Error(
      [
        `${port} is open in process ${holders.join(", ")}. Close that serial monitor or logger first:`,
        "a second reader steals bytes from esptool and has stranded a unit in its ROM bootloader before.",
        `See what it is with: ps -p ${holders.join(",")}`,
      ].join("\n"),
    );
  }
}

/**
 * Identify, check, and write one unit. `build` runs after the identity check, so a wrong or missing
 * board fails in seconds rather than after a compile. Nothing is written in a dry run, or when any
 * check fails.
 */
export function flashUnit(
  target: FlashTarget,
  options: FlashOptions,
  build: () => BuiltImages,
  io: FlashIo,
): FlashResult {
  const candidates = candidatePorts(io.platform, io.listDev());
  const port = selectPort(target, io.platform, candidates, options.port, (path) => io.exists(path));
  refuseHeldPort(port, io);

  io.log(`flash: reading the chip on ${port}`);
  let identity: ChipIdentity;
  try {
    identity = parseIdentity(io.identify(port));
  } catch (error) {
    const reason = error instanceof Error ? error.message : String(error);
    throw new Error(
      [
        `Could not read the chip on ${port}: ${reason}`,
        "Unplug the unit and plug it back in, then run this again. If that does not help, hold",
        `${BOOT_BUTTON[target]} while plugging it in to start the ROM download mode.`,
      ].join("\n"),
    );
  }
  io.log(`flash: ${identity.chip ?? "ESP32-S3"}, MAC ${identity.mac}, ${identity.flashSize} flash`);
  checkIdentity(target, identity, options.expectMac);

  const images = build();
  const buildTable = io.readFile(images.partitions);
  const partitions = parsePartitionTable(buildTable);
  const app = bootApp(partitions);
  const appBytes = io.readFile(images.app);
  if (appBytes.length > app.size) {
    throw new Error(`The ${target} image is ${appBytes.length} bytes; ${app.label} holds ${app.size}.`);
  }

  let segments: Array<[number, string]>;
  if (options.full) {
    io.merge(images.merged, fullImageSegments(partitions, images));
    segments = [[0x0, images.merged]];
    io.log(
      "flash: --full writes bootloader, partition table, OTA selection and app as one image. " +
        "Saved Wi-Fi and anything else on the unit is erased.",
    );
  } else {
    // Writing only the app is right only when the unit already has this build's layout and boots
    // the slot being written. Otherwise the write "succeeds" and the old firmware keeps running.
    const deviceTable = io.readFlash(port, PARTITION_TABLE_OFFSET, PARTITION_TABLE_SIZE);
    if (!deviceTable.equals(buildTable.subarray(0, PARTITION_TABLE_SIZE))) {
      throw new Error(
        [
          "This unit's partition table differs from the build's, so writing only the app would not boot.",
          "It probably runs other firmware. Run again with --full to write everything; that erases saved Wi-Fi.",
        ].join("\n"),
      );
    }
    const ota = otaData(partitions);
    if (ota) {
      const otaApps = partitions.filter((part) => part.type === TYPE_APP && part.subtype >= SUBTYPE_OTA_0);
      const slot = selectedOtaSlot(io.readFlash(port, ota.offset, ota.size), otaApps.length);
      const booting = slot === undefined ? app : otaApps.sort((l, r) => l.subtype - r.subtype)[slot];
      if (booting && booting.offset !== app.offset) {
        throw new Error(
          [
            `This unit boots ${booting.label}, so writing ${app.label} would not change what runs.`,
            "Run again with --full to reset it to the build's layout; that erases saved Wi-Fi.",
          ].join("\n"),
        );
      }
    }
    segments = [[app.offset, images.app]];
    io.log(`flash: writing only ${app.label} at ${hex(app.offset)}; saved Wi-Fi and settings are kept`);
  }

  if (options.dryRun) {
    io.log(`flash: dry run, nothing written. Would run:\n  ${io.describeWrite(port, segments)}`);
    return { port, identity, segments, written: false };
  }
  // The build took a while; something may have opened the port since the first check.
  refuseHeldPort(port, io);
  io.write(port, segments);
  return { port, identity, segments, written: true };
}

export function sha256(path: string): string {
  return createHash("sha256").update(readFileSync(path)).digest("hex");
}

export function fileSize(path: string): number {
  return statSync(path).size;
}
