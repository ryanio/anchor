#!/usr/bin/env node

import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import {
  existsSync,
  lstatSync,
  mkdirSync,
  mkdtempSync,
  readdirSync,
  readFileSync,
  realpathSync,
  rmSync,
  statSync,
  writeFileSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { delimiter, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import {
  bootstrapNativeArduinoCtags,
  nativeArduinoCtagsBuildProperty,
  needsNativeArduinoCtags,
  verifyNativeArduinoCtags,
} from "./device-ctags.ts";
import {
  type BuiltImages,
  candidatePorts,
  type EsptoolDialect,
  esptoolDialect,
  esptoolWord,
  type FlashIo,
  type FlashOptions,
  type FlashTarget,
  fileSize,
  findEsptool,
  flashUnit,
  fullImageSegments,
  normalizeMac,
  parseLsof,
  parsePartitionTable,
  procHolders,
  selectPort,
  sha256,
} from "./device-flash.ts";

export const COMMANDS = ["doctor", "bootstrap", "build", "sim", "image", "flash", "monitor"] as const;
export const TARGETS = ["cardputer", "esp32", "all"] as const;

export type DeviceCommand = (typeof COMMANDS)[number];
export type DeviceTarget = (typeof TARGETS)[number];
type ConcreteTarget = Exclude<DeviceTarget, "all">;

export interface Toolchain {
  schemaVersion: number;
  tools: {
    nodeMajor: number;
    arduinoCli: {
      version: string;
      linuxX64Sha256: string;
      linuxArm64Sha256: string;
      macosArm64Sha256: string;
      macosX64Sha256: string;
    };
    platformioCore: string;
    nativeArduinoCtags: { repository: string; commit: string; version: string };
  };
  cardputer: {
    /** flint, imported as plain files. The app project reaches it through a `flint` symlink. */
    platformDir: string;
    project: string;
    boardEnvironment: string;
    simEnvironment: string;
    platforms: { board: string; sim: string };
    libraries: string[];
  };
  esp32: {
    sketch: string;
    /** An Arduino library (library.properties + src/) passed to arduino-cli with --library. */
    platformLibrary: string;
    fqbn: string;
    boardManagerUrl: string;
    core: string;
    libraries: string[];
    gfxVendor: { repository: string; commit: string; path: string; version: string };
  };
}

export interface DevicePaths {
  root: string;
  cache: string;
  build: string;
  sim: string;
  platformio: string;
  platformioLibdeps: string;
  arduino: string;
  arduinoConfig: string;
  arduinoData: string;
  arduinoDownloads: string;
  arduinoUser: string;
  vendor: string;
  waveshare: string;
}

interface RunOptions {
  cwd?: string;
  env?: NodeJS.ProcessEnv;
  quiet?: boolean;
  timeoutMs?: number;
  /** Hand the terminal to the command, for a serial monitor. Returns no output. */
  interactive?: boolean;
}

export interface CommandRunner {
  run(command: string, args: string[], options?: RunOptions): string;
}

const sourceFile = fileURLToPath(import.meta.url);
const defaultRoot = resolve(dirname(sourceFile), "..");
const SENTINEL_API_KEY = "anchor-ci-compile-placeholder";

function usage(): string {
  return [
    "Usage: node scripts/device.ts <doctor|bootstrap|build|sim|image> <cardputer|esp32|all>",
    "       node scripts/device.ts flash <cardputer|esp32> [--port <path>] [--expect-mac <mac>] [--full] [--dry-run]",
    "       node scripts/device.ts monitor <cardputer|esp32> [--port <path>]",
    "",
    "Examples:",
    "  node scripts/device.ts bootstrap all",
    "  node scripts/device.ts build esp32",
    "  node scripts/device.ts flash cardputer       # build, check the attached unit, write the app",
    "  node scripts/device.ts monitor cardputer     # watch it boot",
    "  node scripts/device.ts image esp32           # merge the last keyless build into one 0x0 image",
    "  CI=true node scripts/device.ts build all  # also compile-checks active API paths",
  ].join("\n");
}

export interface ParsedCli {
  command: DeviceCommand;
  target: DeviceTarget;
  options: FlashOptions;
}

export function parseCli(args: string[]): ParsedCli {
  const [command, target, ...rest] = args;
  if (!COMMANDS.includes(command as DeviceCommand) || !TARGETS.includes(target as DeviceTarget)) {
    throw new Error(usage());
  }
  const options: FlashOptions = { dryRun: false, full: false };
  const unitCommand = command === "flash" || command === "monitor";
  if (!unitCommand) {
    if (rest.length > 0) throw new Error(usage());
    return { command: command as DeviceCommand, target: target as DeviceTarget, options };
  }
  if (target === "all") {
    throw new Error(`${command} works on one unit at a time: name cardputer or esp32.\n\n${usage()}`);
  }
  for (let i = 0; i < rest.length; i++) {
    const flag = rest[i];
    const value = () => {
      const next = rest[++i];
      if (next === undefined || next.startsWith("--"))
        throw new Error(`${flag} needs a value.\n\n${usage()}`);
      return next;
    };
    if (flag === "--port") options.port = value();
    else if (flag === "--expect-mac" && command === "flash") options.expectMac = normalizeMac(value());
    else if (flag === "--dry-run" && command === "flash") options.dryRun = true;
    else if (flag === "--full" && command === "flash") options.full = true;
    else throw new Error(`Unknown option ${flag} for ${command}.\n\n${usage()}`);
  }
  return { command: command as DeviceCommand, target: target as DeviceTarget, options };
}

export function pathsForRoot(root: string): DevicePaths {
  const cache = join(root, ".cache", "device");
  const arduino = join(cache, "arduino");
  const platformio = join(cache, "platformio");
  const vendor = join(cache, "vendor");
  return {
    root,
    cache,
    build: join(cache, "build"),
    sim: join(cache, "sim"),
    platformio,
    platformioLibdeps: join(platformio, "libdeps"),
    arduino,
    arduinoConfig: join(arduino, "arduino-cli.yaml"),
    arduinoData: join(arduino, "data"),
    arduinoDownloads: join(arduino, "downloads"),
    arduinoUser: join(arduino, "user"),
    vendor,
    waveshare: join(vendor, "waveshare"),
  };
}

export function platformioEnvironment(
  paths: DevicePaths,
  buildDir = join(paths.build, "platformio"),
): NodeJS.ProcessEnv {
  return {
    ...process.env,
    PLATFORMIO_CORE_DIR: paths.platformio,
    PLATFORMIO_BUILD_DIR: buildDir,
    PLATFORMIO_LIBDEPS_DIR: paths.platformioLibdeps,
    PLATFORMIO_SETTING_ENABLE_TELEMETRY: "no",
  };
}

export function loadToolchain(root: string): Toolchain {
  const parsed = JSON.parse(readFileSync(join(root, "platform", "toolchain.json"), "utf8")) as Toolchain;
  if (parsed.schemaVersion !== 1)
    throw new Error(`Unsupported platform/toolchain.json schema ${parsed.schemaVersion}`);
  return parsed;
}

function quoted(command: string, args: string[]): string {
  const quote = (part: string) => (/^[A-Za-z0-9_./:=@,+-]+$/.test(part) ? part : JSON.stringify(part));
  return [command, ...args].map(quote).join(" ");
}

export class ProcessRunner implements CommandRunner {
  run(command: string, args: string[], options: RunOptions = {}): string {
    if (!options.quiet) console.log(`$ ${quoted(command, args)}`);
    const result = spawnSync(command, args, {
      cwd: options.cwd,
      env: options.env,
      encoding: "utf8",
      maxBuffer: 128 * 1024 * 1024,
      timeout: options.timeoutMs,
      stdio: options.interactive ? "inherit" : "pipe",
    });
    const output = `${result.stdout ?? ""}${result.stderr ?? ""}`;
    if (!options.quiet && output) process.stdout.write(output);
    if (result.error) {
      if ((result.error as NodeJS.ErrnoException).code === "ENOENT") {
        throw new Error(
          `Missing prerequisite: ${command}. Run 'node scripts/device.ts doctor all' for setup guidance.`,
        );
      }
      if ((result.error as NodeJS.ErrnoException).code === "ETIMEDOUT") {
        throw new Error(`${command} timed out after ${options.timeoutMs} ms`);
      }
      throw result.error;
    }
    if (result.signal) throw new Error(`${command} terminated by ${result.signal}`);
    if (result.status !== 0) throw new Error(`${command} exited with status ${result.status}`);
    return output;
  }
}

function executable(root: string, envName: string, localCandidates: string[], fallback: string): string {
  const override = process.env[envName];
  if (override) return override;
  for (const candidate of localCandidates) {
    const path = join(root, candidate);
    if (existsSync(path)) return path;
  }
  return fallback;
}

/** Where `bootstrap` creates PlatformIO, and where every command looks first. */
export const PLATFORMIO_VENV = ".cache/device/platformio/venv";
/** An older layout some checkouts still have. Used when healthy, never created. */
const LEGACY_PLATFORMIO_VENV = ".cache/tools/pio-venv";

/**
 * Why a virtual environment cannot run, or undefined when its interpreter is there. A venv's
 * `bin/python` is a symlink to the Python that created it, so when Homebrew removes that Python on
 * an upgrade every script in the venv fails to exec, and the error names the script ("pio") rather
 * than the interpreter that is actually missing.
 */
export function brokenVenvReason(venv: string): string | undefined {
  const python = join(venv, "bin", "python");
  try {
    lstatSync(python);
  } catch {
    return `${python} is missing`;
  }
  if (existsSync(python)) return undefined;
  const config = join(venv, "pyvenv.cfg");
  const home = existsSync(config) ? /^home\s*=\s*(.+)$/m.exec(readFileSync(config, "utf8"))?.[1]?.trim() : "";
  return `its interpreter${home ? ` in ${home}` : ""} no longer exists (a Homebrew upgrade removes old Pythons)`;
}

function onPath(name: string): string | undefined {
  for (const directory of (process.env.PATH ?? "").split(delimiter)) {
    if (!directory) continue;
    const path = join(directory, name);
    try {
      if (statSync(path).isFile()) return path;
    } catch {
      // not in this directory
    }
  }
  return undefined;
}

/**
 * Pythons PlatformIO 6.2.0 is known to run on, then whatever python3 is. 3.15 is unproven with
 * it, so a named older version wins over a newer default.
 */
const PYTHON_CANDIDATES = ["python3.12", "python3.13", "python3.11", "python3.10", "python3"];

function choosePython(): string | undefined {
  const override = process.env.ANCHOR_PYTHON;
  if (override) return override;
  for (const name of PYTHON_CANDIDATES) {
    const path = onPath(name);
    if (path) return path;
  }
  return undefined;
}

function platformioRebuildCommand(manifest: Toolchain, python: string): string {
  return [
    `rm -rf ${PLATFORMIO_VENV}`,
    `${python} -m venv ${PLATFORMIO_VENV}`,
    `${PLATFORMIO_VENV}/bin/pip install "platformio==${manifest.tools.platformioCore}"`,
  ].join(" && ");
}

/** The PlatformIO to run: an override, a healthy local venv, then `pio` on PATH. */
export function findPlatformio(root: string, manifest: Toolchain): string {
  const override = process.env.ANCHOR_PIO;
  if (override) return override;
  const broken: string[] = [];
  for (const venv of [PLATFORMIO_VENV, LEGACY_PLATFORMIO_VENV]) {
    if (!existsSync(join(root, venv))) continue;
    const reason = brokenVenvReason(join(root, venv));
    const pio = join(root, venv, "bin", "pio");
    if (!reason && existsSync(pio)) return pio;
    if (reason) broken.push(`${venv}: ${reason}`);
  }
  const global = onPath("pio");
  if (global) return global;
  if (broken.length > 0) {
    const python = choosePython();
    throw new Error(
      [
        `PlatformIO cannot run. ${broken.join("; ")}.`,
        "Recreate it with:",
        "  node scripts/device.ts bootstrap cardputer",
        "or by hand:",
        `  ${platformioRebuildCommand(manifest, python ? (python.split("/").at(-1) as string) : "python3.12")}`,
        ...(python ? [] : ["No Python found: brew install python@3.12 (macOS) or install python3 (Linux)."]),
      ].join("\n"),
    );
  }
  return "pio";
}

// `pio` is resolved on access, so an ESP32-only command never fails over a broken PlatformIO venv.
function tools(
  root: string,
  manifest = loadToolchain(root),
): { readonly arduino: string; readonly pio: string } {
  return {
    arduino: executable(
      root,
      "ANCHOR_ARDUINO_CLI",
      [".cache/device/bin/arduino-cli", ".cache/tools/bin/arduino-cli"],
      "arduino-cli",
    ),
    get pio() {
      return findPlatformio(root, manifest);
    },
  };
}

/**
 * Create PlatformIO Core in its isolated venv unless a working copy of the pinned version is already
 * there or one was named with ANCHOR_PIO. A venv whose interpreter vanished is rebuilt in place.
 */
function ensurePlatformio(root: string, manifest: Toolchain, runner: CommandRunner): void {
  if (process.env.ANCHOR_PIO) return;
  const venv = join(root, PLATFORMIO_VENV);
  const pio = join(venv, "bin", "pio");
  if (existsSync(venv) && !brokenVenvReason(venv) && existsSync(pio)) {
    try {
      if (runner.run(pio, ["--version"], { quiet: true }).includes(manifest.tools.platformioCore)) return;
    } catch {
      // unrunnable: rebuild below
    }
  }
  const python = choosePython();
  if (!python) {
    throw new Error(
      "PlatformIO needs Python 3 with venv: brew install python@3.12 (macOS), or install python3 and its venv module (Linux).",
    );
  }
  const version = runner.run(python, ["--version"], { quiet: true }).trim();
  console.log(`Creating PlatformIO ${manifest.tools.platformioCore} in ${PLATFORMIO_VENV} with ${version}`);
  if (!/Python 3\.1[0-3]\./.test(version)) {
    console.warn(
      `warning: PlatformIO ${manifest.tools.platformioCore} is proven here on Python 3.10 to 3.13, not ${version}. ` +
        "If the install or a build fails, set ANCHOR_PYTHON to another interpreter and bootstrap again.",
    );
  }
  mkdirSync(dirname(venv), { recursive: true });
  runner.run(python, ["-m", "venv", "--clear", venv]);
  runner.run(join(venv, "bin", "pip"), [
    "install",
    "--disable-pip-version-check",
    `platformio==${manifest.tools.platformioCore}`,
  ]);
}

export function arduinoCliRelease(
  manifest: Toolchain,
  platform: NodeJS.Platform = process.platform,
  arch: string = process.arch,
): { url: string; sha256: string } | undefined {
  const { version, linuxX64Sha256, linuxArm64Sha256, macosArm64Sha256, macosX64Sha256 } =
    manifest.tools.arduinoCli;
  const builds: Record<string, [string, string]> = {
    "linux-x64": ["Linux_64bit", linuxX64Sha256],
    "linux-arm64": ["Linux_ARM64", linuxArm64Sha256],
    "darwin-arm64": ["macOS_ARM64", macosArm64Sha256],
    "darwin-x64": ["macOS_64bit", macosX64Sha256],
  };
  const build = builds[`${platform}-${arch}`];
  if (!build) return undefined;
  return {
    url: `https://github.com/arduino/arduino-cli/releases/download/v${version}/arduino-cli_${version}_${build[0]}.tar.gz`,
    sha256: build[1],
  };
}

/**
 * Download the pinned Arduino CLI to .cache/device/bin when no copy of that version is configured,
 * checked against the checksum recorded in platform/toolchain.json before it is unpacked.
 */
function ensureArduinoCli(root: string, manifest: Toolchain, runner: CommandRunner): void {
  if (process.env.ANCHOR_ARDUINO_CLI) return;
  try {
    const current = tools(root, manifest).arduino;
    if (runner.run(current, ["version"], { quiet: true }).includes(manifest.tools.arduinoCli.version)) return;
  } catch {
    // absent or unrunnable: install below
  }
  const release = arduinoCliRelease(manifest);
  if (!release) {
    throw new Error(
      `No pinned Arduino CLI build for ${process.platform}-${process.arch}. Install ${manifest.tools.arduinoCli.version} and set ANCHOR_ARDUINO_CLI.`,
    );
  }
  const bin = join(root, ".cache", "device", "bin");
  mkdirSync(bin, { recursive: true });
  const scratch = mkdtempSync(join(tmpdir(), "anchor-arduino-cli-"));
  try {
    const archive = join(scratch, "arduino-cli.tar.gz");
    runner.run("curl", [
      "--fail",
      "--location",
      "--silent",
      "--show-error",
      release.url,
      "--output",
      archive,
    ]);
    const actual = createHash("sha256").update(readFileSync(archive)).digest("hex");
    if (actual !== release.sha256) {
      throw new Error(`Arduino CLI download has sha256 ${actual}, expected ${release.sha256}; not installed`);
    }
    runner.run("tar", ["-xzf", archive, "-C", bin, "arduino-cli"]);
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
}

function requireOutput(output: string, expected: string, description: string): void {
  if (!output.includes(expected))
    throw new Error(`${description}: expected ${JSON.stringify(expected)} in command output`);
}

function versionOf(spec: string): string {
  const at = spec.lastIndexOf("@");
  if (at < 0) throw new Error(`Expected a pinned package, got ${spec}`);
  return spec.slice(at + 1);
}

function configureArduino(paths: DevicePaths, manifest: Toolchain): void {
  for (const path of [paths.arduino, paths.arduinoData, paths.arduinoDownloads, paths.arduinoUser])
    mkdirSync(path, { recursive: true });
  const config = {
    board_manager: { additional_urls: [manifest.esp32.boardManagerUrl] },
    directories: { data: paths.arduinoData, downloads: paths.arduinoDownloads, user: paths.arduinoUser },
  };
  const text = `${JSON.stringify(config, null, 2)}\n`;
  if (!existsSync(paths.arduinoConfig) || readFileSync(paths.arduinoConfig, "utf8") !== text) {
    writeFileSync(paths.arduinoConfig, text, { mode: 0o600 });
  }
}

function arduinoArgs(paths: DevicePaths, args: string[]): string[] {
  return ["--config-file", paths.arduinoConfig, "--no-color", ...args];
}

function verifyNode(manifest: Toolchain, runner: CommandRunner): void {
  const node = runner.run(process.execPath, ["--version"], { quiet: true });
  requireOutput(node, `v${manifest.tools.nodeMajor}.`, "Node version mismatch");
}

function verifyArduinoTool(root: string, manifest: Toolchain, runner: CommandRunner): void {
  verifyNode(manifest, runner);
  const output = runner.run(tools(root).arduino, ["version"], { quiet: true });
  requireOutput(output, manifest.tools.arduinoCli.version, "arduino-cli version mismatch");
}

function verifyPlatformioTool(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  runner: CommandRunner,
): void {
  verifyNode(manifest, runner);
  const output = runner.run(tools(root).pio, ["--version"], {
    env: platformioEnvironment(paths),
    quiet: true,
  });
  requireOutput(output, manifest.tools.platformioCore, "PlatformIO Core version mismatch");
}

export function platformioConfig(root: string, paths: DevicePaths, manifest: Toolchain): string {
  mkdirSync(paths.platformio, { recursive: true });
  const project = join(root, manifest.cardputer.project);
  const sourceConfig = join(project, "platformio.ini");
  const flintConfig = join(root, manifest.cardputer.platformDir, "flint.ini");
  let config = readFileSync(sourceConfig, "utf8");
  config = config.replace("extra_configs = flint/flint.ini", `extra_configs = ${flintConfig}`);
  if (!config.includes(`extra_configs = ${flintConfig}`)) {
    throw new Error("Could not generate the pinned Cardputer PlatformIO configuration");
  }
  // Resolve the pinned dependency closure before M5Cardputer. Its broad transitive ranges otherwise
  // make PlatformIO install newer M5Unified and M5GFX copies before it reaches our direct pins.
  const dependencyOrder = ["M5GFX", "M5Unified", "IRremote", "M5Cardputer"];
  const boardLibraries = manifest.cardputer.libraries
    .map((library, originalIndex) => ({
      library,
      order: dependencyOrder.findIndex((name) => library.includes(`/${name}@`)),
      originalIndex,
    }))
    .sort((left, right) => {
      const leftOrder = left.order < 0 ? dependencyOrder.length : left.order;
      const rightOrder = right.order < 0 ? dependencyOrder.length : right.order;
      return leftOrder - rightOrder || left.originalIndex - right.originalIndex;
    })
    .map(({ library }) => library)
    .join("\n\t");
  const simLibraries = manifest.cardputer.libraries
    .filter((lib) => lib.includes("M5GFX") || lib.includes("ArduinoJson"))
    .join("\n\t");
  config = config.replace(
    `[env:${manifest.cardputer.boardEnvironment}]\n`,
    [
      `[env:${manifest.cardputer.boardEnvironment}]`,
      `platform = ${manifest.cardputer.platforms.board}`,
      "lib_deps =",
      `\t${boardLibraries}`,
      "",
    ].join("\n"),
  );
  config = config.replace(
    `[env:${manifest.cardputer.simEnvironment}]\n`,
    [
      `[env:${manifest.cardputer.simEnvironment}]`,
      `platform = ${manifest.cardputer.platforms.sim}`,
      "lib_deps =",
      `\t${simLibraries}`,
      "",
    ].join("\n"),
  );
  if (
    !config.includes(`platform = ${manifest.cardputer.platforms.board}`) ||
    !config.includes(`platform = ${manifest.cardputer.platforms.sim}`)
  ) {
    throw new Error("Could not add exact packages to the Cardputer PlatformIO environments");
  }
  const generated = join(paths.platformio, "anchor-cardputer-project", "platformio.ini");
  mkdirSync(dirname(generated), { recursive: true });
  if (!existsSync(generated) || readFileSync(generated, "utf8") !== config) writeFileSync(generated, config);
  return generated;
}

export function cardputerPlatformInstallArgs(
  config: string,
  environment: string,
  platform: string,
): string[] {
  return ["pkg", "install", "-d", dirname(config), "--no-save", "-e", environment, "-p", platform];
}

export function cardputerLibraryInstallArgs(
  config: string,
  environment: string,
  libraries: string[],
): string[] {
  return [
    "pkg",
    "install",
    "-d",
    dirname(config),
    "--no-save",
    "-e",
    environment,
    "--skip-dependencies",
    ...libraries.flatMap((library) => ["-l", library]),
  ];
}

/**
 * flint is plain files at `platformDir`, and the app project reaches it through a `flint` symlink so
 * that every PlatformIO source pattern points down from the project (flint.ini's first rule). A
 * checkout made with `core.symlinks=false` writes that link as a one-line text file, and the build
 * would then fail far from the cause, so say it here.
 */
export function verifyFlint(root: string, manifest: Toolchain): void {
  const platform = join(root, manifest.cardputer.platformDir);
  if (!existsSync(join(platform, "flint.ini"))) {
    throw new Error(`flint is missing: ${manifest.cardputer.platformDir}/flint.ini does not exist`);
  }
  const link = join(root, manifest.cardputer.project, "flint");
  let linked = false;
  try {
    linked = lstatSync(link).isSymbolicLink() && realpathSync(link) === realpathSync(platform);
  } catch {
    linked = false;
  }
  if (!linked) {
    throw new Error(
      `${manifest.cardputer.project}/flint must be a symlink to ${manifest.cardputer.platformDir}. ` +
        "Check the repository out with symlinks enabled (git config core.symlinks true), then restore it " +
        `with: git checkout -- ${manifest.cardputer.project}/flint`,
    );
  }
}

function bootstrapWaveshare(paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  const vendor = manifest.esp32.gfxVendor;
  mkdirSync(paths.vendor, { recursive: true });
  if (!existsSync(join(paths.waveshare, ".git"))) {
    if (existsSync(paths.waveshare) && readdirSync(paths.waveshare).length > 0) {
      throw new Error(`${paths.waveshare} exists but is not a Git checkout; move it aside and retry`);
    }
    mkdirSync(paths.waveshare, { recursive: true });
    runner.run("git", ["init"], { cwd: paths.waveshare });
    runner.run("git", ["remote", "add", "origin", vendor.repository], { cwd: paths.waveshare });
    runner.run("git", ["sparse-checkout", "init", "--cone"], { cwd: paths.waveshare });
    runner.run("git", ["sparse-checkout", "set", vendor.path], { cwd: paths.waveshare });
  }
  runner.run("git", ["fetch", "--depth=1", "origin", vendor.commit], { cwd: paths.waveshare });
  runner.run("git", ["checkout", "--detach", "FETCH_HEAD"], { cwd: paths.waveshare });
  verifyWaveshare(paths, manifest, runner);
}

function verifyWaveshare(paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  const vendor = manifest.esp32.gfxVendor;
  const actual = runner.run("git", ["rev-parse", "HEAD"], { cwd: paths.waveshare, quiet: true }).trim();
  if (actual !== vendor.commit)
    throw new Error(`Waveshare vendor checkout is ${actual}, expected ${vendor.commit}`);
  const properties = readFileSync(join(paths.waveshare, vendor.path, "library.properties"), "utf8");
  requireOutput(properties, `version=${vendor.version}`, "Waveshare GFX version mismatch");
}

function bootstrapCardputer(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  runner: CommandRunner,
): void {
  verifyFlint(root, manifest);
  const config = platformioConfig(root, paths, manifest);
  const { pio } = tools(root);
  runner.run(
    pio,
    cardputerPlatformInstallArgs(
      config,
      manifest.cardputer.boardEnvironment,
      manifest.cardputer.platforms.board,
    ),
    { env: platformioEnvironment(paths) },
  );
  runner.run(
    pio,
    cardputerLibraryInstallArgs(config, manifest.cardputer.boardEnvironment, manifest.cardputer.libraries),
    { env: platformioEnvironment(paths) },
  );
  const simLibraries = manifest.cardputer.libraries.filter(
    (library) => library.includes("M5GFX") || library.includes("ArduinoJson"),
  );
  runner.run(
    pio,
    cardputerPlatformInstallArgs(config, manifest.cardputer.simEnvironment, manifest.cardputer.platforms.sim),
    { env: platformioEnvironment(paths) },
  );
  runner.run(pio, cardputerLibraryInstallArgs(config, manifest.cardputer.simEnvironment, simLibraries), {
    env: platformioEnvironment(paths),
  });
}

function bootstrapEsp32(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  configureArduino(paths, manifest);
  const { arduino } = tools(root);
  runner.run(arduino, arduinoArgs(paths, ["core", "update-index"]));
  runner.run(arduino, arduinoArgs(paths, ["core", "install", manifest.esp32.core]));
  runner.run(arduino, arduinoArgs(paths, ["lib", "update-index"]));
  runner.run(arduino, arduinoArgs(paths, ["lib", "install", ...manifest.esp32.libraries]));
  bootstrapNativeArduinoCtags(root, manifest.tools.nativeArduinoCtags, runner);
  bootstrapWaveshare(paths, manifest, runner);
}

function propertyVersion(path: string): string {
  const text = readFileSync(path, "utf8");
  const match = /^version=(.+)$/m.exec(text);
  if (!match?.[1]) throw new Error(`${path} has no version property`);
  return match[1].trim();
}

function jsonVersion(path: string): string {
  const parsed = JSON.parse(readFileSync(path, "utf8")) as { version?: string };
  if (!parsed.version) throw new Error(`${path} has no version`);
  return parsed.version;
}

function verifyPlatformioPackages(paths: DevicePaths, manifest: Toolchain): void {
  const platform = (spec: string) => spec.slice(0, spec.lastIndexOf("@"));
  for (const spec of [manifest.cardputer.platforms.board, manifest.cardputer.platforms.sim]) {
    const name = platform(spec);
    const actual = jsonVersion(join(paths.platformio, "platforms", name, "platform.json"));
    if (actual !== versionOf(spec))
      throw new Error(`PlatformIO ${name} is ${actual}, expected ${versionOf(spec)}`);
  }
  for (const spec of manifest.cardputer.libraries) {
    const name = platform(spec).split("/").at(-1) as string;
    const actual = propertyVersion(
      join(paths.platformioLibdeps, manifest.cardputer.boardEnvironment, name, "library.properties"),
    );
    if (actual !== versionOf(spec)) throw new Error(`${name} is ${actual}, expected ${versionOf(spec)}`);
  }
  for (const spec of manifest.cardputer.libraries.filter(
    (lib) => lib.includes("M5GFX") || lib.includes("ArduinoJson"),
  )) {
    const name = platform(spec).split("/").at(-1) as string;
    const actual = propertyVersion(
      join(paths.platformioLibdeps, manifest.cardputer.simEnvironment, name, "library.properties"),
    );
    if (actual !== versionOf(spec))
      throw new Error(`${name} simulator library is ${actual}, expected ${versionOf(spec)}`);
  }
}

function doctorCardputer(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  verifyFlint(root, manifest);
  platformioConfig(root, paths, manifest);
  verifyPlatformioPackages(paths, manifest);
  const sdl = runner.run("sdl2-config", ["--version"], { quiet: true }).trim();
  console.log(
    `cardputer: PlatformIO ${manifest.tools.platformioCore}; ${manifest.cardputer.platforms.board}; ${manifest.cardputer.platforms.sim}; SDL ${sdl}; ${manifest.cardputer.boardEnvironment} + ${manifest.cardputer.simEnvironment}`,
  );
}

function doctorEsp32(paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  configureArduino(paths, manifest);
  const coreVersion = versionOf(manifest.esp32.core);
  const platform = join(
    paths.arduinoData,
    "packages",
    "esp32",
    "hardware",
    "esp32",
    coreVersion,
    "platform.txt",
  );
  if (!existsSync(platform))
    throw new Error(`Arduino core ${manifest.esp32.core} is not installed at ${platform}`);
  for (const spec of manifest.esp32.libraries) {
    const name = spec.slice(0, spec.lastIndexOf("@"));
    const actual = propertyVersion(join(paths.arduinoUser, "libraries", name, "library.properties"));
    if (actual !== versionOf(spec)) throw new Error(`${name} is ${actual}, expected ${versionOf(spec)}`);
  }
  verifyWaveshare(paths, manifest, runner);
  verifyNativeArduinoCtags(paths.root, manifest.tools.nativeArduinoCtags, runner);
  for (const compiler of ["cc", "c++"]) runner.run(compiler, ["--version"], { quiet: true });
  const doctorBuild = join(paths.build, "doctor");
  const source = join(doctorBuild, "archive-probe.c");
  const object = join(doctorBuild, "archive-probe.o");
  const archive = join(doctorBuild, "libanchor-device-doctor.a");
  mkdirSync(doctorBuild, { recursive: true });
  writeFileSync(source, "int anchor_device_archive_probe(void) { return 0; }\n");
  try {
    runner.run("cc", ["-c", source, "-o", object], { quiet: true });
    runner.run("ar", ["rcs", archive, object], { quiet: true });
    if (!existsSync(archive)) throw new Error("ar reported success without creating an archive");
  } finally {
    for (const path of [source, object, archive]) rmSync(path, { force: true });
  }
  const ctags = needsNativeArduinoCtags()
    ? `; native ctags ${manifest.tools.nativeArduinoCtags.version}`
    : "";
  console.log(
    `esp32: Arduino CLI ${manifest.tools.arduinoCli.version}; ${manifest.esp32.core}; GFX ${manifest.esp32.gfxVendor.version}; C/C++/ar ready${ctags}; ${manifest.esp32.fqbn}`,
  );
}

function sentinelHeader(directory: string): string {
  mkdirSync(directory, { recursive: true });
  const header = join(directory, "secrets.h");
  writeFileSync(
    header,
    [
      "#pragma once",
      '#pragma message("ANCHOR_DEVICE_NETWORK_SENTINEL")',
      `#define OPENSEA_API_KEY "${SENTINEL_API_KEY}"`,
      '#define WIFI_SSID "anchor-ci-placeholder"',
      '#define WIFI_PASSWORD "anchor-ci-placeholder"',
      '#define ANCHOR_WALLETS "0x0000000000000000000000000000000000000000"',
      "",
    ].join("\n"),
    { mode: 0o600 },
  );
  return directory;
}

export function assertSentinelBinary(path: string): void {
  const firmware = readFileSync(path);
  if (!firmware.includes(Buffer.from(SENTINEL_API_KEY))) {
    throw new Error(`Active-network compile sentinel is absent from ${path}`);
  }
}

function withIncludePath(env: NodeJS.ProcessEnv, include: string): NodeJS.ProcessEnv {
  return { ...env, CPATH: env.CPATH ? `${include}:${env.CPATH}` : include };
}

/** Untracked credential headers a build of `target` would compile in. Never read, only named. */
export function localSecretFiles(root: string, target: ConcreteTarget): string[] {
  const candidates =
    target === "cardputer"
      ? [
          "apps/cardputer/src/secrets.h",
          "platform/cardputer/include/secrets.h",
          "platform/cardputer/src/secrets.h",
        ]
      : ["apps/esp32/pulse/secrets.h", "platform/esp32/src/secrets.h"];
  return candidates.filter((candidate) => existsSync(join(root, candidate)));
}

export function assertNoLocalSecrets(root: string, target: ConcreteTarget): void {
  const found = localSecretFiles(root, target);
  if (found.length > 0) {
    throw new Error(
      `CI compile sentinel refuses local credential files: ${found.join(", ")}. Move them aside before running CI=true.`,
    );
  }
}

function buildCardputer(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  if (process.env.CI === "true") assertNoLocalSecrets(root, "cardputer");
  const { pio } = tools(root);
  verifyFlint(root, manifest);
  verifyPlatformioPackages(paths, manifest);
  const config = platformioConfig(root, paths, manifest);
  runner.run(
    pio,
    [
      "run",
      "-d",
      join(root, manifest.cardputer.project),
      "-c",
      config,
      "-e",
      manifest.cardputer.boardEnvironment,
    ],
    { env: platformioEnvironment(paths) },
  );
  if (process.env.CI !== "true") return;

  const sentinel = join(paths.build, "cardputer-sentinel");
  rmSync(sentinel, { recursive: true, force: true });
  try {
    const include = sentinelHeader(join(sentinel, "include"));
    const output = runner.run(
      pio,
      [
        "run",
        "-d",
        join(root, manifest.cardputer.project),
        "-c",
        config,
        "-e",
        manifest.cardputer.boardEnvironment,
      ],
      {
        env: withIncludePath(platformioEnvironment(paths, join(sentinel, "out")), include),
      },
    );
    requireOutput(
      output,
      "ANCHOR_DEVICE_NETWORK_SENTINEL",
      "Cardputer active-network compile sentinel was not included",
    );
    requireOutput(output, "standalone.cpp", "Cardputer active-network source was not compiled");
    assertSentinelBinary(join(sentinel, "out", manifest.cardputer.boardEnvironment, "firmware.bin"));
  } finally {
    rmSync(sentinel, { recursive: true, force: true });
  }
}

export function esp32CompileArgs(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  build: string,
  verbose = false,
): string[] {
  const vendorLibraries = join(paths.waveshare, dirname(manifest.esp32.gfxVendor.path));
  return arduinoArgs(paths, [
    "compile",
    ...(verbose ? ["--verbose"] : []),
    ...nativeArduinoCtagsBuildProperty(root),
    "--fqbn",
    manifest.esp32.fqbn,
    "--library",
    join(vendorLibraries, "GFX_Library_for_Arduino"),
    "--library",
    join(root, manifest.esp32.platformLibrary),
    "--build-path",
    build,
    join(root, manifest.esp32.sketch),
  ]);
}

function buildEsp32(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  if (process.env.CI === "true") assertNoLocalSecrets(root, "esp32");
  const { arduino } = tools(root);
  doctorEsp32(paths, manifest, runner);
  const build = join(paths.build, "esp32");
  runner.run(arduino, esp32CompileArgs(root, paths, manifest, build));
  if (process.env.CI !== "true") return;

  const sentinel = join(paths.build, "esp32-sentinel");
  rmSync(sentinel, { recursive: true, force: true });
  try {
    const include = sentinelHeader(join(sentinel, "include"));
    const output = runner.run(arduino, esp32CompileArgs(root, paths, manifest, join(sentinel, "out"), true), {
      env: withIncludePath(process.env, include),
    });
    requireOutput(
      output,
      "ANCHOR_DEVICE_NETWORK_SENTINEL",
      "ESP32 active-network compile sentinel was not included",
    );
    requireOutput(output, "pulse/feed.cpp", "ESP32 active-network source was not compiled");
    requireOutput(output, "ArduinoJson", "ESP32 active-network parser dependency was not compiled");
    assertSentinelBinary(join(sentinel, "out", "pulse.ino.bin"));
  } finally {
    rmSync(sentinel, { recursive: true, force: true });
  }
}

function assertShot(directory: string): void {
  const shot = readdirSync(directory).find((name) => name.endsWith(".ppm") || name.endsWith(".png"));
  if (!shot || statSync(join(directory, shot)).size === 0)
    throw new Error(`Simulator wrote no frame under ${directory}`);
}

function simCardputer(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  const output = join(paths.sim, "cardputer");
  rmSync(output, { recursive: true, force: true });
  mkdirSync(output, { recursive: true });
  const env = { ...platformioEnvironment(paths), SDL_VIDEODRIVER: process.env.SDL_VIDEODRIVER ?? "dummy" };
  verifyFlint(root, manifest);
  verifyPlatformioPackages(paths, manifest);
  const config = platformioConfig(root, paths, manifest);
  runner.run(
    tools(root).pio,
    [
      "run",
      "-d",
      join(root, manifest.cardputer.project),
      "-c",
      config,
      "-e",
      manifest.cardputer.simEnvironment,
    ],
    { env },
  );
  const binary = join(env.PLATFORMIO_BUILD_DIR as string, manifest.cardputer.simEnvironment, "program");
  // Anchor OS: the launcher shows the four places of apps/shell/places.h and `1` to `4` open them;
  // inside a place the rows are numbered and their digit opens them. Each scene is a key script
  // played in real time: a frame is taken before each key, 420 ms apart, so "z" (which no screen
  // here uses) is there to wait. The simulator keeps its settings and scores in a file in `output`,
  // the way a unit keeps NVS across a boot, so the scenes run in this order and "me-stats" last
  // shows what the party and Floor Guess scenes before it recorded.
  const scenes: { name: string; keys: string; party?: string }[] = [
    { name: "launcher", keys: "z" },
    // Arrows walk the grid: right, then down.
    { name: "launcher-move", keys: "/.z" },
    { name: "play", keys: "1z" },
    { name: "market", keys: "2zzz" },
    // Open the first token, then step to Holders, then escape back out to the list.
    { name: "market-token", keys: "2zz\\nz\\tz`z" },
    { name: "me", keys: "3z" },
    { name: "settings", keys: "4z" },
    { name: "about", keys: "44z" },
    { name: "wifi", keys: "41z`z" },
    // Floor Guess from Play: guess, deal again after a miss, guess twice more, then escape to Play.
    { name: "floor-guess", keys: "12z;zz\\nz;zz\\nz.zz`z" },
    // Reflex takes any key, so the waits are presses: start, too soon, and try again.
    { name: "reflex", keys: "13z\\nzz" },
    // Party against computer players (`apps/party/party_bots.h`). "1" opens Play, "1" Party.
    // Host, three bots join, start, the countdown, a question, and A picked.
    { name: "party-host", party: "host", keys: `11h${"z".repeat(6)}\\n${"z".repeat(9)}azz` },
    // Join the bot's room and play a two-round game on short clocks to the final scores.
    { name: "party-final", party: "quick", keys: `11z1${"a".repeat(58)}` },
    // Join, and the bot host is switched off in round two.
    { name: "party-hostleft", party: "hostleft", keys: `11z1${"a".repeat(58)}` },
    // Practice: the lobby against computer players, then escape back to Party's menu.
    { name: "party-practice", keys: "11pzzzz`z" },
    // Me after all of the above: the party games and Floor Guess answers they recorded.
    { name: "me-stats", keys: "3z" },
  ];
  for (const scene of scenes) {
    runner.run(
      binary,
      [
        "--keys",
        scene.keys,
        "--shot",
        join(output, scene.name),
        "--quit-after",
        String(scene.keys.length * 420 + 1500),
      ],
      {
        cwd: output,
        env: scene.party ? { ...env, ANCHOR_PARTY_SIM: scene.party } : env,
        timeoutMs: 60_000,
      },
    );
  }
  assertShot(output);
  hostChecks(
    root,
    join(paths.platformioLibdeps, manifest.cardputer.simEnvironment, "ArduinoJson", "src"),
    runner,
  );
}

/**
 * The firmware host programs, with the OpenSea core's JSON parsers required rather than skipped.
 *
 * The plain unit-test job has no board toolchain, so its run of scripts/firmware-host.test.ts skips
 * the programs that need ArduinoJson. Each firmware job has just installed the pinned copy, so it
 * runs the whole file against that copy and a missing library is a failure.
 */
function hostChecks(root: string, arduinoJson: string, runner: CommandRunner): void {
  runner.run(process.execPath, ["--test", join(root, "scripts", "firmware-host.test.ts")], {
    cwd: root,
    env: { ...process.env, ANCHOR_ARDUINOJSON_DIR: arduinoJson, ANCHOR_REQUIRE_ARDUINOJSON: "1" },
  });
}

function keypadTaps(points: string[]): string[] {
  return points.flatMap((point) => ["--tap", point]);
}

/**
 * Keypad taps written against the keypad's old rectangle (y 152 to 428), moved onto its current one
 * (y 128 to 428, under the header row). Columns did not move. Each key is still hit inside its own
 * bounds: the rows only grew.
 */
function keys(points: string[]): string[] {
  return points.map((point) => {
    const [x, y] = point.split(",").map(Number);
    return `${x},${Math.round(128 + ((y - 152) * 300) / 276)}`;
  });
}

function simEsp32(root: string, paths: DevicePaths, manifest: Toolchain, runner: CommandRunner): void {
  doctorEsp32(paths, manifest, runner);
  const output = join(paths.sim, "esp32");
  rmSync(output, { recursive: true, force: true });
  mkdirSync(output, { recursive: true });
  const gfx = join(paths.waveshare, manifest.esp32.gfxVendor.path, "src");
  const lvgl = join(paths.arduinoUser, "libraries", "lvgl");
  runner.run(
    "bash",
    [join(root, "apps", "esp32", "sim", "lvgl.sh"), "--shot", join(output, "pulse"), "--quit-after", "1000"],
    { env: { ...process.env, ANCHOR_GFX_DIR: gfx, ANCHOR_LVGL_DIR: lvgl } },
  );
  assertShot(output);
  hostChecks(root, join(paths.arduinoUser, "libraries", "ArduinoJson", "src"), runner);
  // Exercise the real LVGL screens with scripted input. Fixture data and credentials only.
  const binary = join(root, "apps", "esp32", "sim", "build", "pulse-lvgl-sim");
  // Home is a 2x2 grid of the four places; each opens with one tap. Every screen keeps the touch
  // grid (pulse_design.h), and the simulator fails a run whose final screen breaks it.
  const home = { play: "99,209", market: "269,209", me: "99,359", settings: "269,359" };
  const back = "68,56";
  const toTrending = `${home.market} 184,182`;
  const toWifi = `${home.settings} 99,182`;
  const toParty = `${home.play} 184,182`;
  const toFloor = `${home.play} 184,350`;
  const crowded = Array.from(
    { length: 32 },
    (_, i) => `Conference-${i.toString().padStart(2, "0")}-long-network-name:-${35 + i}`,
  ).join(",");
  const cases = [
    {
      name: "home",
      taps: "",
      extra: ["--battery", "78"],
      labels: ["Play", "Market", "Me", "Settings", "Moon", "78%"],
    },
    { name: "play", taps: home.play, labels: ["Play", "Party", "Floor Guess"] },
    { name: "market", taps: home.market, labels: ["Market", "Trending", "Spin"] },
    {
      name: "me",
      taps: home.me,
      labels: ["Me", "Moon", "Halo", "Party points", "Best guess streak", "0 of 0"],
    },
    // The name is Party's name, changed here: Moon is followed by Gem.
    { name: "me-name", taps: `${home.me} 99,164`, labels: ["Gem"] },
    { name: "settings", taps: home.settings, labels: ["Settings", "Wi-Fi", "Sound", "Brightness", "About"] },
    { name: "sound", taps: `${home.settings} 269,182`, labels: ["Sound", "Quiet"] },
    { name: "brightness", taps: `${home.settings} 99,350`, labels: ["Brightness", "High"] },
    {
      name: "about",
      taps: `${home.settings} 269,350`,
      extra: ["--battery", "82"],
      labels: ["About", "Anchor", "ESP32-S3 AMOLED 1.8", "Power off"],
    },
    // Switching the unit off: Settings, About, Power off, and the confirmation on the top layer.
    {
      name: "power-from-about",
      taps: `${home.settings} 269,350 184,380`,
      extra: ["--battery", "82"],
      labels: ["Power off?", "Power off", "Cancel"],
    },
    // The battery chip on home still answers a long hold, for whoever already knows it.
    {
      name: "power-from-home",
      taps: "",
      extra: ["--battery", "82", "--hold", "262,26,3500", "--wait"],
      labels: ["Power off?", "Power off", "Cancel"],
    },
    { name: "explore", taps: toTrending, labels: ["Trending", "STONK  $0.2400", "solana  •  -4.58%"] },
    { name: "token", taps: `${toTrending} 184,184`, labels: ["STONK", "Price", "$0.2400"] },
    {
      name: "lost-detail",
      thenFeed: "lost",
      taps: `${toTrending} 184,184`,
      labels: ["STONK", "Price", "$0.2400"],
      extra: ["--expect-visible-prefix", "Saved / stale |"],
    },
    { name: "back", taps: `${toTrending} 184,184 ${back}`, labels: ["Trending"] },
    // A swipe in from the left edge is Back too: token to Trending, and Market to home.
    {
      name: "swipe-back",
      taps: `${toTrending} 184,184`,
      extra: ["--drag", "6,240,220,240,240", "--wait"],
      labels: ["Trending", "STONK  $0.2400"],
    },
    {
      name: "swipe-home",
      taps: home.market,
      extra: ["--drag", "6,240,220,240,240", "--wait"],
      labels: ["Me", "Settings"],
    },
    { name: "wifi", taps: toWifi, labels: ["Wi-Fi", "Rescan", "Hidden network..."] },
    // Network names must be readable whole. At the larger row font the signal and security text
    // once shared the name's line and cut "Skylark Cafe" to "Skylar...".
    {
      name: "wifi-names",
      networks: "HomeNet:-42,Skylark Cafe:-58:open",
      taps: toWifi,
      labels: ["HomeNet", "Skylark Cafe", "-58 dBm  open"],
    },
    {
      name: "forget-cancel",
      taps: toWifi,
      extra: ["--wait", "--tap", "184,390", "--tap", "270,317"],
      labels: ["Wi-Fi", "Forget saved networks..."],
      savedAfter: true,
    },
    {
      name: "forget-confirm",
      taps: toWifi,
      extra: ["--wait", "--tap", "184,390", "--tap", "90,317"],
      labels: ["Wi-Fi"],
      savedAfter: false,
    },
    // The keypad, end to end: a hidden network's name and then its passphrase, typed through
    // groups, both cases, a symbol, and digits. The saved profile must hold exactly what was typed.
    {
      name: "keypad-chooser",
      taps: toWifi,
      extra: ["--wait", "--tap", "184,292", ...keypadTaps(keys(["304,254"]))],
      labels: ["Hidden network: type its name"],
    },
    {
      name: "keypad-join",
      taps: toWifi,
      extra: [
        "--wait",
        "--tap",
        "184,292",
        // "Demo": D from def's upper row, then e, m, o, and a stray e removed with a slow 700 ms press
        // on delete, which must remove exactly one character. Delete once fired on press and repeated
        // from 400 ms, so that press removed three, the name became "De" and the join failed. Next.
        ...keypadTaps(
          keys(["184,183", "49,290", "184,183", "184,195", "184,254", "64,195", "184,254", "304,195"]),
        ),
        ...keypadTaps(keys(["184,183", "184,195"])),
        "--hold",
        `${keys(["226,396"])[0]},700`,
        ...keypadTaps(keys(["319,396"])),
        // "Pass-123": P, a, s, s; the symbol page's ". , - _" for "-"; letters, digits, 1 2 3. Join.
        ...keypadTaps(
          keys([
            "304,254",
            "49,290",
            "64,183",
            "64,195",
            "304,254",
            "319,195",
            "304,254",
            "319,195",
            "139,396",
            "64,183",
            "229,219",
            "49,396",
            "49,396",
            "64,183",
            "184,183",
            "304,183",
            "319,396",
          ]),
        ),
        "--wait",
        "--wait",
      ],
      labels: [],
      nvsIncludes: "506173732d313233",
    },
    // The periodic health line an endurance run on the glass is read from. It first prints a
    // minute after boot, so this run lasts just past that.
    {
      name: "health",
      taps: toTrending,
      extra: ["--quit-after", "61500", "--expect-serial", "anchor-pulse-lvgl: health up=6"],
      labels: ["Trending"],
    },
    // A unit with nothing saved, which is how the first Waveshare unit arrived: Wi-Fi opens by
    // itself, a listed network is picked, "password" is typed on the keypad, and the join is saved.
    {
      name: "first-join",
      unprovisioned: true,
      networks: "HomeNet:-42,Skylark Cafe:-58:open",
      feed: "no-credentials",
      taps: "",
      extra: [
        "--wait",
        "--wait",
        "--tap",
        "184,184",
        ...keypadTaps(
          keys([
            "304,254",
            "49,195",
            "64,183",
            "64,195",
            "304,254",
            "319,195",
            "304,254",
            "319,195",
            "184,325",
            "49,195",
            "184,254",
            "304,195",
            "304,254",
            "229,195",
            "184,183",
            "64,195",
            "319,396",
          ]),
        ),
        "--wait",
        "--wait",
        "--wait",
      ],
      labels: ["Connected", "HomeNet"],
      nvsIncludes: "70617373776f7264",
    },
    // The companion on home says the top trending token, and says it again after a place is left.
    {
      name: "companion",
      taps: "",
      extra: ["--lead", "3000"],
      labels: ["STONK is trending", "$0.2400, -4.58% today"],
    },
    {
      name: "companion-return",
      taps: `${home.market} ${back}`,
      labels: ["STONK is trending", "$0.2400, -4.58% today"],
    },
    // The pool's tightest moment: a 32-network scan opened from home.
    {
      name: "wifi-crowded",
      networks: crowded,
      taps: toWifi,
      extra: ["--wait"],
      labels: ["32 networks, strongest first."],
    },
    // A swipe up the crowded list scrolls it and lights no row on the way. The theme's pressed
    // darken and grow landed at touch-down, before the 10 px scroll threshold, so every swipe flashed
    // the row it started on.
    {
      name: "wifi-drag",
      networks: crowded,
      taps: toWifi,
      extra: ["--wait", "--expect-steady-drag", "--drag", "180,320,180,150,400", "--wait"],
      labels: ["32 networks, strongest first."],
    },
    // Me, Face, a tap on the face for the next one, and "Use this face": Me says the new face, and
    // home wears it.
    {
      name: "face-pick",
      taps: `${home.me} 269,164 184,188 184,380`,
      labels: ["Me", "Visor"],
    },
    {
      name: "face-home",
      taps: `${home.me} 269,164 184,188 184,380 ${back}`,
      labels: ["Play", "STONK is trending"],
    },
    // Floor Guess from Play, then four calls, and Me counts them.
    { name: "floor", taps: toFloor, labels: ["Floor Guess", "Higher", "Lower"] },
    {
      name: "floor-stats",
      taps: `${toFloor} 99,380 99,380 99,380 99,380 ${back} ${back} ${home.me}`,
      labels: ["Me", "Best guess streak", "Guesses right", "33%"],
      nvsIncludes: "me/stats\t",
    },
    { name: "spin", taps: `${home.market} 184,350`, labels: ["Spin", "Flick the wheel"] },
    // Party: a desk of computer players from `apps/party/party_bots.h` over the real protocol.
    // Play, Party; Host a room, the bots join, Start, a pick, the reveal, the final scores, which go
    // to Me's stats, the rooms list, practice, and a joined room whose host is switched off.
    {
      name: "party-home",
      taps: toParty,
      labels: [
        "Party",
        "You are Moon",
        "Join",
        "Practice",
        "Host a room",
        "Deck: OpenSea trending, 2026-12-05",
      ],
    },
    {
      name: "party-lobby",
      taps: "184,380",
      extra: ["--party", "host", "--wait", "--wait", "--expect-visible-prefix", "Start"],
      labels: ["Moon's room", "Deck: OpenSea trending, 2026-12-05"],
    },
    {
      name: "party-question",
      taps: "184,380",
      extra: ["--party", "host", "--wait", "--wait", "--tap", "184,380", "--wait", "--wait", "--wait"],
      labels: ["Higher price?", "Tap the bigger one", "neet", "CLAUDIA"],
    },
    {
      name: "party-answered",
      taps: "184,380",
      extra: [
        "--party",
        "host",
        "--wait",
        "--wait",
        "--tap",
        "184,380",
        "--wait",
        "--wait",
        "--wait",
        "--tap",
        "99,246",
        // Half a second after the pick, before the bots have all answered and the round reveals.
        "--quit-after",
        "10400",
      ],
      labels: ["Higher price?", "Locked in: A"],
    },
    {
      name: "party-reveal",
      taps: "184,380",
      extra: [
        "--party",
        "host",
        "--wait",
        "--wait",
        "--tap",
        "184,380",
        "--wait",
        "--wait",
        "--wait",
        "--tap",
        "99,246",
        // The round reveals once every bot has answered; stop inside its four seconds.
        "--quit-after",
        "13000",
        "--expect-visible-prefix",
        "Right!",
      ],
      labels: ["$0.0190"],
    },
    {
      name: "party-final",
      taps: "184,380",
      extra: [
        "--party",
        "host",
        "--gap",
        "4000",
        "--tap",
        "184,380",
        ...Array.from({ length: 30 }, () => ["--tap", "99,246"]).flat(),
        "--expect-visible-prefix",
        "Fren wins",
      ],
      labels: ["Play again", "Moon", "970"],
      nvsIncludes: "me/stats\t",
    },
    {
      name: "party-rooms",
      taps: "99,194",
      extra: ["--party", "join", "--wait", "--wait", "--expect-visible-prefix", "Kraken's room"],
      labels: ["Rooms nearby"],
    },
    {
      name: "party-practice",
      taps: "269,194",
      extra: ["--party", "host", "--wait", "--wait", "--expect-visible-prefix", "Start"],
      labels: ["Practice with bots, deck 2026-12-05"],
    },
    {
      name: "party-hostleft",
      taps: "99,194",
      extra: [
        "--party",
        "hostleft",
        "--gap",
        "3000",
        "--tap",
        "184,152",
        ...Array.from({ length: 10 }, () => ["--tap", "269,246"]).flat(),
      ],
      labels: ["Host left", "Kraken's room went quiet.", "Back to Party"],
    },
  ];
  for (const scenario of cases) {
    runner.run(
      binary,
      [
        "--nvs",
        join(output, `${scenario.name}.nvs`),
        ...(scenario.unprovisioned ? [] : ["--saved", "Demo:fixturepass"]),
        "--networks",
        scenario.networks ?? "Demo:-40",
        "--feed",
        scenario.feed ?? "portfolio",
        "--taps",
        scenario.taps,
        ...(scenario.thenFeed ? ["--then-feed", scenario.thenFeed] : []),
        ...(scenario.extra ?? []),
        "--shot",
        join(output, scenario.name),
        ...scenario.labels.flatMap((label) => ["--expect-visible", label]),
      ],
      { cwd: output, timeoutMs: 30_000 },
    );
    if (scenario.nvsIncludes !== undefined) {
      if (!readFileSync(join(output, `${scenario.name}.nvs`), "utf8").includes(scenario.nvsIncludes)) {
        throw new Error(`${scenario.name}: the saved profile does not hold what was typed on the keypad`);
      }
    }
    if (scenario.savedAfter !== undefined) {
      const saved = readFileSync(join(output, `${scenario.name}.nvs`), "utf8").includes("44656d6f");
      if (saved !== scenario.savedAfter) {
        throw new Error(`${scenario.name}: saved Demo profile did not match the confirmation choice`);
      }
    }
  }
}

export function concreteTargets(target: DeviceTarget): ConcreteTarget[] {
  return target === "all" ? ["cardputer", "esp32"] : [target];
}

export function forEachTarget(target: DeviceTarget, action: (target: ConcreteTarget) => void): void {
  for (const selected of concreteTargets(target)) action(selected);
}

/** Where `build` leaves each target's images, as its own build system names them. */
export function builtImages(paths: DevicePaths, manifest: Toolchain, target: FlashTarget): BuiltImages {
  const merged = join(paths.build, "flash", `${target}-full.bin`);
  if (target === "cardputer") {
    const out = join(paths.build, "platformio", manifest.cardputer.boardEnvironment);
    return {
      app: join(out, "firmware.bin"),
      bootloader: join(out, "bootloader.bin"),
      partitions: join(out, "partitions.bin"),
      bootApp0: join(
        paths.platformio,
        "packages",
        "framework-arduinoespressif32",
        "tools",
        "partitions",
        "boot_app0.bin",
      ),
      merged,
    };
  }
  const out = join(paths.build, "esp32");
  const sketch = manifest.esp32.sketch.split("/").at(-1) as string;
  return {
    app: join(out, `${sketch}.ino.bin`),
    bootloader: join(out, `${sketch}.ino.bootloader.bin`),
    partitions: join(out, `${sketch}.ino.partitions.bin`),
    bootApp0: join(out, "boot_app0.bin"),
    merged,
  };
}

function requireImages(images: BuiltImages, full: boolean): void {
  const needed = full ? [images.app, images.bootloader, images.partitions, images.bootApp0] : [images.app];
  const missing = [images.partitions, ...needed].filter((path) => !existsSync(path));
  if (missing.length > 0) throw new Error(`The build did not leave ${missing.join(", ")}`);
}

function platformioPython(root: string, manifest: Toolchain): string | undefined {
  try {
    const python = join(dirname(findPlatformio(root, manifest)), "python");
    return existsSync(python) ? python : undefined;
  } catch {
    return undefined;
  }
}

function portHolders(port: string): number[] {
  if (process.platform === "linux") return procHolders(port);
  // lsof exits 1 and prints nothing when no process has the file open.
  const result = spawnSync("lsof", ["-t", port], { encoding: "utf8" });
  if (result.error) throw new Error(`Could not run lsof to check ${port} is free: ${result.error.message}`);
  return parseLsof(result.stdout ?? "");
}

function esptoolIo(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  target: FlashTarget,
  runner: CommandRunner,
): FlashIo {
  let resolved: { command: string; prefix: string[]; dialect: EsptoolDialect } | undefined;
  const esptool = () => {
    if (resolved) return resolved;
    const location = findEsptool(paths.arduinoData, paths.platformio, platformioPython(root, manifest));
    if (!location) {
      throw new Error(
        `No esptool in the pinned toolchain. Run 'node scripts/device.ts bootstrap ${target}' first.`,
      );
    }
    const version = runner.run(location.command, [...location.prefix, "version"], { quiet: true });
    resolved = { ...location, dialect: esptoolDialect(version) };
    return resolved;
  };
  const args = (port: string | undefined, ...rest: string[]) => {
    const tool = esptool();
    return [
      ...tool.prefix,
      "--chip",
      "esp32s3",
      ...(port ? ["--port", port] : []),
      ...rest.map((part) =>
        part.startsWith("0x") || part.includes("/") ? part : esptoolWord(tool.dialect, part),
      ),
    ];
  };
  const segmentArgs = (segments: Array<[number, string]>) =>
    segments.flatMap(([offset, path]) => [`0x${offset.toString(16)}`, path]);
  const writeArgs = (port: string, segments: Array<[number, string]>) =>
    args(port, "--baud", "921600", "--after", "hard-reset", "write-flash", ...segmentArgs(segments));
  return {
    platform: process.platform,
    listDev: () => readdirSync("/dev"),
    exists: (path) => existsSync(path),
    holders: portHolders,
    identify: (port) => runner.run(esptool().command, args(port, "flash-id")),
    readFlash: (port, offset, size) => {
      const scratch = mkdtempSync(join(tmpdir(), "anchor-flash-read-"));
      try {
        const file = join(scratch, "region.bin");
        runner.run(
          esptool().command,
          args(port, "read-flash", `0x${offset.toString(16)}`, `0x${size.toString(16)}`, file),
          { quiet: true },
        );
        return readFileSync(file);
      } finally {
        rmSync(scratch, { recursive: true, force: true });
      }
    },
    merge: (output, segments) => {
      mkdirSync(dirname(output), { recursive: true });
      runner.run(esptool().command, args(undefined, "merge-bin", "-o", output, ...segmentArgs(segments)));
    },
    write: (port, segments) => {
      runner.run(esptool().command, writeArgs(port, segments));
    },
    describeWrite: (port, segments) => quoted(esptool().command, writeArgs(port, segments)),
    readFile: (path) => readFileSync(path),
    log: (line) => console.log(line),
  };
}

function buildForFlash(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  target: FlashTarget,
  runner: CommandRunner,
): void {
  const secrets = localSecretFiles(root, target);
  if (secrets.length > 0) {
    console.warn(
      [
        `note: building with ${secrets.join(", ")}.`,
        "Whatever key it holds is compiled into the image and kept in plain text in the unit's flash,",
        "where anyone holding the unit can read it out over USB. Use a read-only key, never a PAT.",
      ].join("\n"),
    );
  } else {
    console.log(
      `note: no ${target} secrets.h, so the unit's OpenSea reader is compiled in its disabled state.`,
    );
  }
  if (target === "cardputer") {
    verifyPlatformioTool(root, paths, manifest, runner);
    buildCardputer(root, paths, manifest, runner);
  } else {
    verifyArduinoTool(root, manifest, runner);
    buildEsp32(root, paths, manifest, runner);
  }
}

function flash(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  target: FlashTarget,
  options: FlashOptions,
  runner: CommandRunner,
): void {
  if (process.env.CI === "true") throw new Error("flash writes to hardware and does not run under CI=true");
  const images = builtImages(paths, manifest, target);
  const io = esptoolIo(root, paths, manifest, target, runner);
  const result = flashUnit(
    target,
    options,
    () => {
      buildForFlash(root, paths, manifest, target, runner);
      requireImages(images, options.full);
      return images;
    },
    io,
  );
  const monitorHint = `node scripts/device.ts monitor ${target}${options.port ? ` --port ${result.port}` : ""}`;
  if (!result.written) {
    console.log(
      `flash: dry run passed every check for ${target} on ${result.port}. Run without --dry-run to write.`,
    );
    return;
  }
  const image = options.full ? images.merged : images.app;
  console.log(
    [
      "",
      `flash: done. Wrote the ${target} ${options.full ? "full image" : "app"} (${fileSize(image)} bytes, sha256 ${sha256(image).slice(0, 16)}) ` +
        `to MAC ${result.identity.mac} on ${result.port}; esptool verified it on the unit and reset it.`,
      `Watch it boot: ${monitorHint}`,
    ].join("\n"),
  );
}

/**
 * Merge the last build of `target` into one image that starts at 0x0, for a browser flasher or
 * `esptool write-flash 0x0`. It must never carry a credential, so it refuses while a local
 * secrets.h exists (the last build may have used it) and checks the CI placeholder is absent.
 */
function fullImage(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  target: FlashTarget,
  runner: CommandRunner,
): void {
  const secrets = localSecretFiles(root, target);
  if (secrets.length > 0) {
    throw new Error(
      `image publishes keyless firmware only; move ${secrets.join(", ")} aside, run build again, then image.`,
    );
  }
  const images = builtImages(paths, manifest, target);
  requireImages(images, true);
  const segments = fullImageSegments(parsePartitionTable(readFileSync(images.partitions)), images);
  esptoolIo(root, paths, manifest, target, runner).merge(images.merged, segments);
  if (readFileSync(images.merged).includes(Buffer.from(SENTINEL_API_KEY))) {
    rmSync(images.merged, { force: true });
    throw new Error(`${images.merged} contained the CI placeholder key and was deleted`);
  }
  console.log(`image: ${images.merged} (${fileSize(images.merged)} bytes, sha256 ${sha256(images.merged)})`);
}

function monitor(
  root: string,
  paths: DevicePaths,
  manifest: Toolchain,
  target: FlashTarget,
  options: FlashOptions,
  runner: CommandRunner,
): void {
  const port = selectPort(
    target,
    process.platform,
    candidatePorts(process.platform, readdirSync("/dev")),
    options.port,
    existsSync,
  );
  const holders = portHolders(port);
  if (holders.length > 0) throw new Error(`${port} is already open in process ${holders.join(", ")}.`);
  console.log(`monitor: ${port} at 115200 baud. Press Ctrl+C to stop.`);
  if (target === "cardputer") {
    runner.run(tools(root, manifest).pio, ["device", "monitor", "--port", port, "--baud", "115200"], {
      env: platformioEnvironment(paths),
      interactive: true,
    });
  } else {
    runner.run(
      tools(root, manifest).arduino,
      arduinoArgs(paths, ["monitor", "--port", port, "--config", "baudrate=115200"]),
      { interactive: true },
    );
  }
}

export function execute(
  command: DeviceCommand,
  target: DeviceTarget,
  root = defaultRoot,
  runner: CommandRunner = new ProcessRunner(),
  options: FlashOptions = { dryRun: false, full: false },
): void {
  const paths = pathsForRoot(root);
  const manifest = loadToolchain(root);
  mkdirSync(paths.cache, { recursive: true });

  if (command === "image") {
    forEachTarget(target, (selected) => fullImage(root, paths, manifest, selected, runner));
    return;
  }
  if (command === "flash" || command === "monitor") {
    if (target === "all") throw new Error(`${command} works on one unit at a time`);
    if (command === "flash") flash(root, paths, manifest, target, options, runner);
    else monitor(root, paths, manifest, target, options, runner);
    return;
  }

  forEachTarget(target, (selected) => {
    if (command === "bootstrap") {
      if (selected === "cardputer") ensurePlatformio(root, manifest, runner);
      else ensureArduinoCli(root, manifest, runner);
    }
    if (selected === "cardputer") verifyPlatformioTool(root, paths, manifest, runner);
    else verifyArduinoTool(root, manifest, runner);
    if (command === "bootstrap") {
      if (selected === "cardputer") bootstrapCardputer(root, paths, manifest, runner);
      else bootstrapEsp32(root, paths, manifest, runner);
    } else if (command === "doctor") {
      if (selected === "cardputer") doctorCardputer(root, paths, manifest, runner);
      else doctorEsp32(paths, manifest, runner);
    } else if (command === "build") {
      if (selected === "cardputer") buildCardputer(root, paths, manifest, runner);
      else buildEsp32(root, paths, manifest, runner);
    } else if (selected === "cardputer") {
      simCardputer(root, paths, manifest, runner);
    } else {
      simEsp32(root, paths, manifest, runner);
    }
  });
}

function main(): void {
  try {
    const { command, target, options } = parseCli(process.argv.slice(2));
    execute(command, target, defaultRoot, new ProcessRunner(), options);
  } catch (error) {
    console.error(error instanceof Error ? error.message : String(error));
    process.exitCode = 1;
  }
}

if (process.argv[1] && resolve(process.argv[1]) === sourceFile) main();
