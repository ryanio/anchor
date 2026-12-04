/**
 * The TypeScript readers and the C++ OpenSea core agree about the same recorded responses.
 *
 * `opensea/core/fixtures_test.cpp` reads every response in `opensea/fixtures/` the way both handhelds
 * do and writes `golden.json`: the strings the devices display and the raw figure each was formatted
 * from. `scripts/firmware-host.test.ts` fails when the C++ stops producing that file. This test reads
 * the same responses through the desktop's readers and fails when they stop agreeing with it, so a
 * change to either side that the other did not make is a red CI run rather than two devices and a
 * desktop quietly showing different numbers.
 *
 * The C++ needs ArduinoJson and runs in the firmware jobs; this needs only Node and the service's
 * installed `@opensea/sdk`, and runs in the plain test job, which is the job a service-only change
 * triggers.
 *
 * The device reads the API's snake_case; the desktop reads the camelCase that `@opensea/sdk`'s
 * `camelizeResponse` produces, so the responses go through the SDK's own `camelizeKeysDeep` first.
 */

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { dirname, join } from "node:path";
import { describe, test } from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import {
  readTokenActivity,
  readTokenHolders,
  readTrendingTokens,
} from "../apps/streamdeck/src/state/discovery.ts";
import { combinePortfolio, type Fanned } from "../opensea/service/src/aggregate.ts";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");
const FIXTURES = join(ROOT, "opensea", "fixtures");

interface Golden {
  readonly trending: {
    readonly source: string;
    readonly rows: readonly {
      readonly symbol: string;
      readonly name: string;
      readonly chain: string;
      readonly address: string;
      readonly raw: {
        readonly usdPrice: number;
        readonly priceChange24h: number;
        readonly volume24h: number;
      };
    }[];
  };
  readonly holders: {
    readonly source: string;
    readonly token: { readonly chain: string; readonly address: string };
    readonly raw: { readonly totalCount: number; readonly healthLabel: string };
    readonly rows: readonly {
      readonly raw: {
        readonly ownerAddress: string;
        readonly percentageHeld: number;
        readonly usdValue: number;
      };
    }[];
  };
  readonly activity: {
    readonly source: string;
    readonly rows: readonly { readonly buy: boolean; readonly raw: { readonly amountUsd: number } }[];
  };
  readonly portfolio: {
    readonly sources: readonly (string | null)[];
    readonly display: { readonly covered: number; readonly configured: number };
    readonly decimal: {
      readonly totalValueUsd: string;
      readonly nftValueUsd: string;
      readonly pnlAbsolute: string;
      readonly pnlPercentage: string;
    };
  };
}

const golden = JSON.parse(readFileSync(join(FIXTURES, "golden.json"), "utf8")) as Golden;

function fixture(name: string): unknown {
  return JSON.parse(readFileSync(join(FIXTURES, name), "utf8"));
}

// The SDK the service depends on, resolved from the service's own install.
const sdkEntry = createRequire(join(ROOT, "opensea", "service", "package.json")).resolve("@opensea/sdk");
const { camelizeKeysDeep } = (await import(pathToFileURL(sdkEntry).href)) as {
  camelizeKeysDeep: <T>(value: T) => unknown;
};

/**
 * Within a millionth, relatively. ArduinoJson 7 keeps a JSON number with few enough significant
 * digits as a 32-bit float, so `"percentage_held": 5.83418` reaches the device as 5.8341798782...
 * Every display string formats to two decimals or three significant figures, far above that error.
 */
function close(device: number, desktop: number | null, what: string): void {
  assert.notEqual(desktop, null, `${what}: the desktop reader has no value`);
  const scale = Math.max(Math.abs(device), Math.abs(desktop!), 1e-12);
  assert.ok(Math.abs(device - desktop!) / scale < 1e-6, `${what}: device ${device}, desktop ${desktop}`);
}

/** "4382.840" and "4382.84" are one amount; `sumDecimals` keeps its inputs' scale and the C++ does not. */
function decimal(value: string | null): string | null {
  if (value === null || !value.includes(".")) return value;
  return value.replace(/0+$/, "").replace(/\.$/, "");
}

describe("the desktop's readers agree with the devices' core over the recorded responses", () => {
  test("trending rows: same tokens, same identity, same figures, in the same order", () => {
    const rows = readTrendingTokens(camelizeKeysDeep(fixture(golden.trending.source)));
    assert.equal(rows.length, golden.trending.rows.length);
    golden.trending.rows.forEach((device, i) => {
      const desktop = rows[i]!;
      assert.equal(desktop.symbol, device.symbol);
      assert.equal(desktop.name, device.name);
      assert.equal(desktop.chain, device.chain);
      assert.equal(desktop.address, device.address);
      close(device.raw.usdPrice, desktop.usdPrice, `${device.symbol} price`);
      close(device.raw.priceChange24h, desktop.priceChange24h, `${device.symbol} 24h change`);
      close(device.raw.volume24h, desktop.volume24h, `${device.symbol} volume`);
    });
  });

  test("holders: same owners in the same order, same shares, same total and health", () => {
    const holders = readTokenHolders(camelizeKeysDeep(fixture(golden.holders.source)));
    assert.equal(holders.totalCount, golden.holders.raw.totalCount);
    assert.equal(holders.healthLabel, golden.holders.raw.healthLabel);
    assert.ok(holders.holders.length >= golden.holders.rows.length);
    golden.holders.rows.forEach((device, i) => {
      const desktop = holders.holders[i]!;
      assert.equal(desktop.ownerAddress, device.raw.ownerAddress);
      close(device.raw.percentageHeld, desktop.percentageHeld, `holder ${i + 1} share`);
      close(device.raw.usdValue, desktop.usdValue, `holder ${i + 1} value`);
    });
  });

  test("activity: the swaps that involve the opened token, which way each went, and its dollar figure", () => {
    const token = golden.holders.token.address;
    const events = readTokenActivity(camelizeKeysDeep(fixture(golden.activity.source))).filter(
      (e) => e.fromSymbolOrAddress === token || e.toSymbolOrAddress === token,
    );
    assert.equal(events.length, golden.activity.rows.length);
    golden.activity.rows.forEach((device, i) => {
      const desktop = events[i]!;
      assert.equal(desktop.toSymbolOrAddress === token, device.buy, `swap ${i + 1} direction`);
      close(device.raw.amountUsd, desktop.amountUsd, `swap ${i + 1} amount`);
    });
  });

  test("portfolio: the same total, NFT value, move and percentage, over the wallets that answered", () => {
    const results = golden.portfolio.sources.map((source, i) =>
      source === null
        ? { wallet: `wallet-${i}`, ok: false as const, error: "OpenSea returned a server error" }
        : { wallet: `wallet-${i}`, ok: true as const, value: camelizeKeysDeep(fixture(source)) },
    );
    const fanned: Fanned<unknown> = {
      results,
      ok: results.flatMap((r) => (r.ok ? [{ wallet: r.wallet, value: r.value }] : [])),
      incomplete: results.flatMap((r) => (r.ok ? [] : [r.wallet])),
    };
    const combined = combinePortfolio(fanned);
    const device = golden.portfolio.decimal;
    assert.equal(decimal(combined.stats.totalValueUsd), device.totalValueUsd);
    assert.equal(decimal(combined.stats.nftValueUsd), device.nftValueUsd);
    assert.equal(decimal(combined.stats.pnlAbsolute), device.pnlAbsolute);
    assert.equal(combined.stats.pnlPercentage, device.pnlPercentage);
    assert.equal(combined.wallets.length, golden.portfolio.display.covered);
    assert.equal(results.length, golden.portfolio.display.configured);
  });
});
