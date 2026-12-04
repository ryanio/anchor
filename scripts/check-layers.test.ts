import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { findViolations } from "./check-layers.ts";

const SCRIPT = join(dirname(fileURLToPath(import.meta.url)), "check-layers.ts");

function tree(files: Record<string, string>): string {
  const root = mkdtempSync(join(tmpdir(), "anchor-layers-"));
  for (const [path, text] of Object.entries(files)) {
    mkdirSync(dirname(join(root, path)), { recursive: true });
    writeFileSync(join(root, path), text);
  }
  return root;
}

/** A small tree that obeys the rule in every direction it allows. */
const CLEAN = {
  "platform/common/format.h": "#pragma once\n#include <stdint.h>\n",
  "platform/esp32/src/touch.cpp": '#include "touch.h"\n#include "../../common/format.h"\n',
  "platform/esp32/src/touch.h": "#pragma once\n",
  "opensea/core/rows.h": '#include "../../platform/common/format.h"\n',
  "opensea/service/src/index.ts": 'import { x } from "./x.ts";\nimport { y } from "../../../scripts/y.ts";\n',
  "apps/esp32/pulse/pulse.ino":
    '#include "../../../platform/esp32/src/touch.h"\n#include "../../../opensea/core/rows.h"\n',
  "apps/widget/model.js": 'import { z } from "../../opensea/service/src/z.ts";\n',
};

describe("the layering check", () => {
  test("passes on this repository", () => {
    assert.deepEqual(findViolations(), []);
  });

  test("passes on a tree where every dependency points down", () => {
    const root = tree(CLEAN);
    try {
      assert.deepEqual(findViolations(root), []);
    } finally {
      rmSync(root, { recursive: true });
    }
  });

  test("fails on a platform header that includes OpenSea code", () => {
    const root = tree({
      ...CLEAN,
      "platform/esp32/src/touch.cpp": '#include "touch.h"\n#include "../../../opensea/core/rows.h"\n',
    });
    try {
      assert.deepEqual(findViolations(root), [
        {
          file: "platform/esp32/src/touch.cpp",
          line: 2,
          specifier: "../../../opensea/core/rows.h",
          reaches: "opensea",
        },
      ]);
    } finally {
      rmSync(root, { recursive: true });
    }
  });

  test("fails on each way of reaching up, from platform/ and from opensea/", () => {
    const root = tree({
      ...CLEAN,
      "platform/common/bad.h": '#include "apps/esp32/pulse/feed.h"\n',
      "platform/esp32/sim/tool.ts": 'export { a } from "../../../apps/streamdeck/src/a.ts";\n',
      "platform/esp32/sim/lazy.mjs": 'const m = await import("../../../opensea/service/src/m.ts");\n',
      "opensea/service/src/bad.ts": 'import { w } from "../../../apps/widget/w.js";\n',
      "opensea/core/req.cjs": 'const r = require("../../apps/widget/r.js");\n',
    });
    try {
      assert.deepEqual(
        findViolations(root).map((v) => `${v.file} -> ${v.reaches}`),
        [
          "opensea/core/req.cjs -> apps",
          "opensea/service/src/bad.ts -> apps",
          "platform/common/bad.h -> apps",
          "platform/esp32/sim/lazy.mjs -> opensea",
          "platform/esp32/sim/tool.ts -> apps",
        ],
      );
    } finally {
      rmSync(root, { recursive: true });
    }
  });

  test("ignores dependencies, build output and symbolic links", () => {
    const root = tree({
      ...CLEAN,
      "opensea/service/node_modules/pkg/index.js": 'import "../../../../apps/widget/x.js";\n',
      "platform/cardputer/.pio/build/gen.h": '#include "../../../../apps/cardputer/src/x.h"\n',
    });
    symlinkSync(join(root, "apps"), join(root, "platform", "apps-link"));
    try {
      assert.deepEqual(findViolations(root), []);
    } finally {
      rmSync(root, { recursive: true });
    }
  });

  test("as a command, exits 0 on this repository and 1 on a planted violation", () => {
    const clean = spawnSync(process.execPath, [SCRIPT], { encoding: "utf8" });
    assert.equal(clean.status, 0, clean.stderr);
    assert.match(clean.stdout, /depend downward only/);

    const root = tree({ ...CLEAN, "opensea/core/bad.h": '#include "../../apps/esp32/pulse/feed.h"\n' });
    try {
      const planted = spawnSync(process.execPath, [SCRIPT, root], { encoding: "utf8" });
      assert.equal(planted.status, 1);
      assert.match(
        planted.stderr,
        /opensea\/core\/bad\.h:1: "\.\.\/\.\.\/apps\/esp32\/pulse\/feed\.h" reaches apps\//,
      );
    } finally {
      rmSync(root, { recursive: true });
    }
  });
});
