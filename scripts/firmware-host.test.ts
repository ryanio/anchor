/**
 * The firmware's host-side C++ checks, compiled with the host `c++` and run.
 *
 * Each program is its own test and fails by exiting non-zero; the quiet ones also print nothing on
 * success. CI has a compiler and must run all of them, so a missing `c++` fails there and only
 * skips on a machine without one.
 *
 * They live here rather than in a workspace because they cross every layer: platform/common,
 * opensea/core, both platforms and both apps. `node --test scripts/` runs them in CI.
 */

import assert from "node:assert/strict";
import { execFile, spawnSync } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";

const run = promisify(execFile);
const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");
const COMMON = join(ROOT, "platform", "common");
const ESP32_PLATFORM = join(ROOT, "platform", "esp32");
const ESP32 = join(ROOT, "apps", "esp32");
const FLINT = join(ROOT, "platform", "cardputer");
const CARDPUTER = join(ROOT, "apps", "cardputer");
const OPENSEA_CORE = join(ROOT, "opensea", "core");
const FIXTURES = join(ROOT, "opensea", "fixtures");
const PARTY = join(ROOT, "apps", "party");
const HAS_COMPILER = spawnSync("c++", ["--version"], { stdio: "ignore" }).status === 0;

/**
 * Where ArduinoJson's headers are, for the OpenSea core's parsers.
 *
 * Both firmwares pin ArduinoJson 7.2.0 and `node scripts/device.ts bootstrap` installs it, but the
 * plain unit-test job does not bootstrap a board toolchain. So a program that parses JSON looks for
 * the bootstrapped copy (or `ANCHOR_ARDUINOJSON_DIR`) and skips, saying why, when there is none.
 * `node scripts/device.ts sim` runs this file with `ANCHOR_REQUIRE_ARDUINOJSON=1` in both firmware CI
 * jobs, so there a missing library fails instead of skipping.
 */
function arduinoJsonInclude(): string | null {
  const named = process.env.ANCHOR_ARDUINOJSON_DIR;
  if (named !== undefined && named !== "") return named;
  const device = join(ROOT, ".cache", "device");
  const candidates = [
    join(device, "arduino", "user", "libraries", "ArduinoJson", "src"),
    join(device, "platformio", "libdeps", "sim-anchor", "ArduinoJson", "src"),
    join(device, "platformio", "libdeps", "cardputer-adv-anchor", "ArduinoJson", "src"),
  ];
  return candidates.find((dir) => existsSync(join(dir, "ArduinoJson.h"))) ?? null;
}
const ARDUINOJSON = arduinoJsonInclude();
const REQUIRE_ARDUINOJSON = process.env.ANCHOR_REQUIRE_ARDUINOJSON === "1";

interface HostProgram {
  readonly name: string;
  readonly sources: readonly string[];
  readonly includes?: readonly string[];
  /** Arguments for the built program, given a scratch directory it may write to. */
  readonly args?: (work: string) => string[];
  /** Success is also silence: any output is a failed check. */
  readonly quiet?: boolean;
  /** Compiles against ArduinoJson; see `arduinoJsonInclude`. */
  readonly arduinoJson?: boolean;
  /**
   * A JSON file the program's stdout must equal, compared as parsed JSON. `ANCHOR_WRITE_GOLDEN=1`
   * rewrites the file from the program instead, after a deliberate change to what a device shows;
   * `npm run format` then puts it back in the repository's JSON style.
   */
  readonly golden?: string;
}

const PROGRAMS: readonly HostProgram[] = [
  {
    // Party mode's radio callback hands frames to the loop through this ring and nothing else.
    name: "the radio ring hands frames from a callback to the loop in order and drops when full",
    sources: [join(COMMON, "radio_ring_test.cpp")],
    quiet: true,
  },
  {
    // Wire format, rules, and whole games over a lossy, duplicating, reordering simulated air.
    name: "party mode survives lost, duplicated and reordered packets, rejoins, a vanished host, and ties",
    sources: [join(PARTY, "host", "party_test.cpp")],
    quiet: true,
  },
  {
    name: "both handhelds format money and untrusted text with one shared, pinned implementation",
    sources: [join(COMMON, "display_format_test.cpp")],
    quiet: true,
  },
  {
    name: "both handhelds describe a reading's age with one shared, wrap-safe function",
    sources: [join(COMMON, "freshness_test.cpp")],
    quiet: true,
  },
  {
    name: "firmware requests reject cancelled generations and keep their bounded slot",
    sources: [join(COMMON, "request_gate_test.cpp")],
    quiet: true,
  },
  {
    // The companion must never say a number the rest of the unit does not show.
    name: "the ESP32 companion reacts to the readings and says only what the feed formatted",
    sources: [join(ESP32, "host", "companion.cpp")],
    quiet: true,
  },
  {
    // The trending reader both handhelds share, over a captured live response and hostile rows.
    name: "both handhelds read a trending response into the same rows and drop rows they cannot identify",
    sources: [join(OPENSEA_CORE, "trending_rows_test.cpp")],
    arduinoJson: true,
    args: () => [join(FIXTURES, "trending-2026-09-23.json")],
    quiet: true,
  },
  {
    // Every OpenSea path, parser and sum in opensea/core over the recorded responses, and the
    // values both devices display from them. scripts/opensea-golden.test.ts holds the TypeScript
    // readers to the same file.
    name: "the OpenSea core builds safe URLs and reads every recorded response into the values both devices display",
    sources: [join(OPENSEA_CORE, "fixtures_test.cpp")],
    arduinoJson: true,
    args: () => [FIXTURES],
    golden: join(FIXTURES, "golden.json"),
  },
  {
    // Idle dimming, motion, and the fidget wheel decide what the unit does when nobody is looking.
    name: "the ESP32 charm dims on idle, reads motion conservatively, and settles the wheel on a slice",
    sources: [join(ESP32_PLATFORM, "host", "charm.cpp")],
    quiet: true,
  },
  {
    // The keypad layout decides which characters a passphrase can contain.
    name: "the ESP32 keypad reaches every printable ASCII character in three taps or fewer",
    sources: [join(ESP32_PLATFORM, "host", "keypad.cpp")],
    quiet: true,
  },
  {
    // What a person types becomes a path segment of an OpenSea request, and the list is the store.
    name: "the ESP32 wallet list refuses unsafe lookups, duplicates and overflow, and round-trips its store",
    sources: [join(ESP32, "host", "wallets.cpp")],
    quiet: true,
  },
  {
    name: "ESP32 feed requests invalidate obsolete work without freeing an active worker early",
    sources: [join(ESP32, "host", "feed_request.cpp")],
  },
  {
    name: "ESP32 Preferences round-trip the largest four-profile blob and scope destructive operations",
    sources: [
      join(ESP32_PLATFORM, "host", "preferences.cpp"),
      join(ESP32_PLATFORM, "sim", "src", "prefs_sim.cpp"),
    ],
    includes: [join(ESP32_PLATFORM, "sim", "include")],
    args: (work) => [join(work, "preferences.txt")],
  },
  {
    name: "Cardputer requests publish into loop-owned state only for current generations",
    sources: [join(CARDPUTER, "host", "request_publication.cpp")],
    includes: [join(CARDPUTER, "src")],
  },
  {
    // Cancelling a fetch used to spin Stream::timedRead for 8 s without yielding: a watchdog reboot.
    name: "Cardputer response reads stop at once when cancelled and yield while they wait",
    sources: [join(CARDPUTER, "host", "bounded_read.cpp")],
    includes: [join(CARDPUTER, "src")],
  },
  {
    name: "Cardputer Floor Guess judges the readings on its cards and only deals comparable pairs",
    sources: [join(CARDPUTER, "host", "floor_rules.cpp")],
    includes: [join(CARDPUTER, "src")],
  },
  {
    name: "Cardputer chain and address together identify a detail",
    sources: [join(CARDPUTER, "host", "token_identity.cpp")],
    includes: [join(CARDPUTER, "src")],
  },
  {
    name: "Cardputer rejects identities that would change during a bounded copy",
    sources: [join(CARDPUTER, "host", "token_identity_input.cpp")],
    includes: [join(CARDPUTER, "src")],
  },
  {
    // flint's own CI ran these as "network state regressions" until it was imported here.
    name: "flint's network lifecycle steps through its states without a radio",
    sources: [join(FLINT, "test", "net_lifecycle_test.cpp")],
    includes: [join(FLINT, "src")],
  },
  {
    name: "flint's network profiles bring up a radio only for the profiles that ask for one",
    sources: [join(FLINT, "test", "net_profiles_test.cpp")],
    includes: [join(FLINT, "sim", "include"), join(FLINT, "src")],
  },
];

describe("firmware host programs", {
  concurrency: true,
  skip: !HAS_COMPILER && process.env.CI !== "true",
}, () => {
  for (const program of PROGRAMS) {
    const withoutJson = program.arduinoJson === true && ARDUINOJSON === null && !REQUIRE_ARDUINOJSON;
    const skip = withoutJson
      ? "ArduinoJson is not bootstrapped here; `node scripts/device.ts sim` runs this in both firmware CI jobs"
      : false;
    test(program.name, { skip }, async () => {
      assert.equal(HAS_COMPILER, true, "c++ is required to run the firmware host checks in CI");
      if (program.arduinoJson) {
        assert.notEqual(ARDUINOJSON, null, "ANCHOR_REQUIRE_ARDUINOJSON is set but ArduinoJson was not found");
      }
      const work = mkdtempSync(join(tmpdir(), "anchor-firmware-host-"));
      try {
        const binary = join(work, "program");
        const includes = [...(program.includes ?? []), ...(program.arduinoJson ? [ARDUINOJSON!] : [])].map(
          (dir) => `-I${dir}`,
        );
        await run("c++", [
          "-std=c++17",
          "-Wall",
          "-Wextra",
          "-Werror",
          ...includes,
          "-o",
          binary,
          ...program.sources,
        ]);
        const result = spawnSync(binary, program.args?.(work) ?? [], { encoding: "utf8" });
        assert.equal(result.status, 0, result.stderr || result.stdout);
        if (program.quiet) assert.equal(result.stdout, "");
        if (program.golden !== undefined) {
          const produced: unknown = JSON.parse(result.stdout);
          if (process.env.ANCHOR_WRITE_GOLDEN === "1") {
            writeFileSync(program.golden, `${JSON.stringify(produced, null, 2)}\n`);
          } else {
            const expected: unknown = JSON.parse(readFileSync(program.golden, "utf8"));
            assert.deepEqual(
              produced,
              expected,
              `${program.golden} no longer matches what the devices display. If the change is deliberate, ` +
                "rerun with ANCHOR_WRITE_GOLDEN=1, run `npm run format`, and review the diff.",
            );
          }
        }
      } finally {
        rmSync(work, { recursive: true, force: true });
      }
    });
  }
});

// flint's CI also failed when the simulator's baked-in fixtures drifted from the JSON they are generated
// from. The check is flint's own script and needs nothing but Python's standard library.
const HAS_PYTHON = spawnSync("python3", ["--version"], { stdio: "ignore" }).status === 0;

describe("flint generated files", { skip: !HAS_PYTHON && process.env.CI !== "true" }, () => {
  test("the simulator's bundled fixtures match the captures they are generated from", () => {
    const result = spawnSync("python3", [join(FLINT, "tools", "fixtures", "bundle.py"), "--check"], {
      encoding: "utf8",
    });
    assert.equal(result.status, 0, result.stderr || result.stdout);
  });
});

// Every unit at a party must play the same cards, and those cards are the dated fixture's.
describe("party deck", () => {
  test("party_dataset.h holds the dated trending fixture's readings exactly", () => {
    const header = readFileSync(join(PARTY, "party_dataset.h"), "utf8");
    const date = /DATASET_DATE = "([0-9-]+)"/.exec(header)?.[1];
    assert.ok(date, "party_dataset.h names no DATASET_DATE");
    const fixture = JSON.parse(readFileSync(join(FIXTURES, `trending-${date}.json`), "utf8")) as {
      tokens: {
        symbol: string;
        name: string;
        chain: string;
        usd_price: string;
        price_change_24h: number;
        volume_24h: number;
      }[];
    };
    const cards = [
      ...header.matchAll(/\{"([^"]+)", "([^"]+)", "([^"]+)",\s*([-0-9.e]+),\s*([-0-9.e]+),\s*([-0-9.e]+)\}/g),
    ];
    assert.ok(cards.length >= 4, "party_dataset.h has too few cards to play");
    for (const [, symbol, name, chain, price, change, volume] of cards) {
      const token = fixture.tokens.find((t) => t.symbol === symbol && t.chain === chain);
      assert.ok(token, `${symbol} on ${chain} is not in the ${date} fixture`);
      assert.equal(name, token.name);
      assert.equal(Number(price), Number(token.usd_price));
      assert.equal(Number(change), token.price_change_24h);
      assert.equal(Number(volume), token.volume_24h);
    }
  });
});
