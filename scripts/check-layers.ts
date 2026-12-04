#!/usr/bin/env node
/**
 * The layering rule from AGENTS.md, checked: code depends downward only.
 *
 * Nothing under `platform/` may include or import anything from `opensea/` or `apps/`, and nothing
 * under `opensea/` may import from `apps/`. This reads every C, C++, Arduino and JavaScript or
 * TypeScript source under those two layers, takes each `#include "..."`, `import ... from "..."`,
 * `export ... from "..."`, `import("...")` and `require("...")`, resolves it against the file that
 * names it, and reports any that lands in a layer above.
 *
 *   node scripts/check-layers.ts [root]   exits 1 and lists each violation, or exits 0
 */

import { readdirSync, readFileSync } from "node:fs";
import { dirname, extname, join, normalize, relative, sep } from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");

/** Each layer, and the layers its code may not reach. */
export const RULES: ReadonlyArray<{ readonly layer: string; readonly forbidden: readonly string[] }> = [
  { layer: "platform", forbidden: ["opensea", "apps"] },
  { layer: "opensea", forbidden: ["apps"] },
];

const SOURCE_EXTENSIONS = new Set([
  ".c",
  ".cc",
  ".cpp",
  ".h",
  ".hpp",
  ".ino",
  ".js",
  ".mjs",
  ".cjs",
  ".ts",
  ".mts",
]);

/** Generated, vendored or built trees: none of it is code anybody in this repository wrote. */
const SKIPPED_DIRECTORIES = new Set(["node_modules", ".pio", "build", "dist", ".cache"]);

const PATTERNS = [
  /^\s*#\s*include\s*"([^"]+)"/gm,
  /\bimport\s[^;]*?\bfrom\s*["']([^"']+)["']/g,
  /\bexport\s[^;]*?\bfrom\s*["']([^"']+)["']/g,
  /\bimport\s*\(\s*["']([^"']+)["']\s*\)/g,
  /\brequire\s*\(\s*["']([^"']+)["']\s*\)/g,
  /^\s*import\s*["']([^"']+)["']/gm,
];

export interface Violation {
  /** Repository-relative path of the file that reaches up. */
  readonly file: string;
  readonly line: number;
  /** What the file wrote. */
  readonly specifier: string;
  /** The layer it reached. */
  readonly reaches: string;
}

function* sourceFiles(directory: string): Generator<string> {
  let entries: ReturnType<typeof readdirSync<{ withFileTypes: true }>>;
  try {
    entries = readdirSync(directory, { withFileTypes: true });
  } catch {
    return;
  }
  for (const entry of entries) {
    // Not followed: a link is somebody else's tree, and `apps/cardputer/flint` points down anyway.
    if (entry.isSymbolicLink()) continue;
    const path = join(directory, entry.name);
    if (entry.isDirectory()) {
      if (!SKIPPED_DIRECTORIES.has(entry.name)) yield* sourceFiles(path);
    } else if (entry.isFile() && SOURCE_EXTENSIONS.has(extname(entry.name))) {
      yield path;
    }
  }
}

/** The top-level directory a specifier lands in, or null when it leaves the repository or is a package. */
function landsIn(root: string, file: string, specifier: string): string | null {
  let target: string;
  if (specifier.startsWith("./") || specifier.startsWith("../")) {
    target = normalize(join(dirname(file), specifier));
  } else if (/^(platform|opensea|apps)\//.test(specifier)) {
    // An include resolved through `-I` at the repository root names the layer outright.
    target = join(root, specifier);
  } else {
    return null;
  }
  const from = relative(root, target);
  if (from.startsWith("..")) return null;
  return from.split(sep)[0] ?? null;
}

function lineOf(text: string, index: number): number {
  let line = 1;
  for (let i = 0; i < index; i++) if (text.charCodeAt(i) === 10) line++;
  return line;
}

export function findViolations(root: string = ROOT): Violation[] {
  const found: Violation[] = [];
  for (const { layer, forbidden } of RULES) {
    for (const file of sourceFiles(join(root, layer))) {
      const text = readFileSync(file, "utf8");
      for (const pattern of PATTERNS) {
        for (const match of text.matchAll(pattern)) {
          const specifier = match[1];
          if (specifier === undefined) continue;
          const reaches = landsIn(root, file, specifier);
          if (reaches !== null && forbidden.includes(reaches)) {
            found.push({
              file: relative(root, file),
              line: lineOf(text, match.index ?? 0),
              specifier,
              reaches,
            });
          }
        }
      }
    }
  }
  return found.sort((a, b) => a.file.localeCompare(b.file) || a.line - b.line);
}

if (process.argv[1] !== undefined && fileURLToPath(import.meta.url) === normalize(process.argv[1])) {
  const violations = findViolations(process.argv[2] ?? ROOT);
  if (violations.length === 0) {
    process.stdout.write("layers: platform/ and opensea/ depend downward only\n");
  } else {
    for (const v of violations) {
      process.stderr.write(`${v.file}:${v.line}: "${v.specifier}" reaches ${v.reaches}/\n`);
    }
    process.stderr.write(
      `layers: ${violations.length} upward dependenc${violations.length === 1 ? "y" : "ies"}. ` +
        'See "Layout and the layering rule" in AGENTS.md.\n',
    );
    process.exit(1);
  }
}
