import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import {
  arduinoCliRelease,
  assertNoLocalSecrets,
  assertSentinelBinary,
  cardputerLibraryInstallArgs,
  cardputerPlatformInstallArgs,
  concreteTargets,
  esp32CompileArgs,
  findPlatformio,
  forEachTarget,
  loadToolchain,
  ProcessRunner,
  parseCli,
  pathsForRoot,
  platformioConfig,
  platformioEnvironment,
  verifyFlint,
} from "./device.ts";

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), "..");

describe("CLI parser", () => {
  test("accepts one known command and one known target", () => {
    const none = { dryRun: false, full: false };
    assert.deepEqual(parseCli(["build", "esp32"]), { command: "build", target: "esp32", options: none });
    assert.deepEqual(parseCli(["sim", "all"]), { command: "sim", target: "all", options: none });
  });

  test("rejects missing, extra, and unknown arguments with usage", () => {
    for (const args of [
      [],
      ["build"],
      ["upload", "esp32"],
      ["build", "cardputer", "extra"],
      ["build", "esp32", "--dry-run"],
      ["flash", "esp32", "--force"],
      ["flash", "esp32", "--port"],
      ["monitor", "esp32", "--full"],
    ]) {
      assert.throws(() => parseCli(args), /Usage: node scripts\/device\.ts/, args.join(" "));
    }
  });

  test("flash and monitor take one unit and their own options", () => {
    assert.deepEqual(
      parseCli([
        "flash",
        "cardputer",
        "--port",
        "/dev/cu.usbmodem101",
        "--expect-mac",
        "10-20-BA-76-2E-80",
        "--dry-run",
      ]),
      {
        command: "flash",
        target: "cardputer",
        options: { port: "/dev/cu.usbmodem101", expectMac: "10:20:ba:76:2e:80", dryRun: true, full: false },
      },
    );
    assert.equal(parseCli(["flash", "esp32", "--full"]).options.full, true);
    assert.equal(parseCli(["monitor", "esp32", "--port", "/dev/ttyACM0"]).options.port, "/dev/ttyACM0");
    assert.throws(() => parseCli(["flash", "all"]), /one unit at a time/);
    assert.throws(() => parseCli(["flash", "esp32", "--expect-mac", "3a:d3:f0"]), /full MAC/);
  });
});

describe("PlatformIO discovery", () => {
  test("a venv whose Python was removed is named, with the command that rebuilds it", () => {
    const root = mkdtempSync(join(tmpdir(), "anchor-device-venv-test-"));
    const saved = { PATH: process.env.PATH, ANCHOR_PIO: process.env.ANCHOR_PIO };
    try {
      // The layout Homebrew leaves behind when it removes the Python a venv was made with.
      const venv = join(root, ".cache/tools/pio-venv");
      mkdirSync(join(venv, "bin"), { recursive: true });
      symlinkSync("/opt/homebrew/opt/python@3.13/bin/python3.13-removed", join(venv, "bin", "python"));
      writeFileSync(join(venv, "bin", "pio"), "#!/work/.cache/tools/pio-venv/bin/python\n");
      writeFileSync(join(venv, "pyvenv.cfg"), "home = /opt/homebrew/opt/python@3.13/bin\n");
      process.env.PATH = "";
      delete process.env.ANCHOR_PIO;
      assert.throws(
        () => findPlatformio(root, loadToolchain(ROOT)),
        (error: Error) =>
          error.message.includes("/opt/homebrew/opt/python@3.13/bin no longer exists") &&
          error.message.includes("bootstrap cardputer") &&
          error.message.includes('pip install "platformio==6.2.0"'),
      );
    } finally {
      process.env.PATH = saved.PATH;
      if (saved.ANCHOR_PIO !== undefined) process.env.ANCHOR_PIO = saved.ANCHOR_PIO;
      rmSync(root, { recursive: true, force: true });
    }
  });

  test("bootstrap downloads a pinned Arduino CLI for both Mac architectures and Linux", () => {
    const manifest = loadToolchain(ROOT);
    for (const [platform, arch, asset] of [
      ["darwin", "arm64", "macOS_ARM64"],
      ["darwin", "x64", "macOS_64bit"],
      ["linux", "x64", "Linux_64bit"],
    ] as const) {
      const release = arduinoCliRelease(manifest, platform, arch);
      assert.ok(release?.url.endsWith(`_${asset}.tar.gz`), `${platform}-${arch}`);
      assert.match(release?.sha256 ?? "", /^[0-9a-f]{64}$/);
    }
    assert.equal(arduinoCliRelease(manifest, "win32", "x64"), undefined);
  });
});

describe("tool isolation", () => {
  test("keeps PlatformIO state inside the selected checkout", () => {
    const paths = pathsForRoot("/work/anchor");
    const env = platformioEnvironment(paths);
    assert.equal(env.PLATFORMIO_CORE_DIR, "/work/anchor/.cache/device/platformio");
    assert.equal(env.PLATFORMIO_BUILD_DIR, "/work/anchor/.cache/device/build/platformio");
    assert.equal(env.PLATFORMIO_LIBDEPS_DIR, "/work/anchor/.cache/device/platformio/libdeps");
    assert.equal(env.PLATFORMIO_SETTING_ENABLE_TELEMETRY, "no");
    assert.equal(paths.arduino, "/work/anchor/.cache/device/arduino");
  });

  test("generates direct exact Cardputer constraints over flint's compatible ranges", () => {
    const manifest = loadToolchain(ROOT);
    // Sources come from the checkout; the generated file goes to a temp cache, not the checkout's.
    const cache = mkdtempSync(join(tmpdir(), "anchor-device-platformio-test-"));
    try {
      const generated = platformioConfig(ROOT, pathsForRoot(cache), manifest);
      const config = readFileSync(generated, "utf8");
      for (const library of manifest.cardputer.libraries) assert.ok(config.includes(library), library);
      assert.ok(config.indexOf("m5stack/M5GFX@") < config.indexOf("m5stack/M5Unified@"));
      assert.ok(config.indexOf("m5stack/M5Unified@") < config.indexOf("m5stack/M5Cardputer@"));
      assert.equal(config.includes("project_dir ="), false, "project location comes from pio run -d");
      assert.equal(generated.endsWith("/anchor-cardputer-project/platformio.ini"), true);
      assert.ok(
        config.includes(`extra_configs = ${join(ROOT, manifest.cardputer.platformDir, "flint.ini")}`),
        "flint.ini comes from the imported platform, not a submodule",
      );
    } finally {
      rmSync(cache, { recursive: true, force: true });
    }
  });

  test("installs the platform, then the exact Cardputer library closure without its dependencies", () => {
    const config = "/work/anchor/.cache/device/platformio/anchor-cardputer-project/platformio.ini";
    assert.deepEqual(cardputerPlatformInstallArgs(config, "cardputer-adv-anchor", "espressif32@6.12.0"), [
      "pkg",
      "install",
      "-d",
      "/work/anchor/.cache/device/platformio/anchor-cardputer-project",
      "--no-save",
      "-e",
      "cardputer-adv-anchor",
      "-p",
      "espressif32@6.12.0",
    ]);
    assert.deepEqual(
      cardputerLibraryInstallArgs(config, "cardputer-adv-anchor", [
        "m5stack/M5Cardputer@1.1.1",
        "m5stack/M5Unified@0.2.22",
      ]),
      [
        "pkg",
        "install",
        "-d",
        "/work/anchor/.cache/device/platformio/anchor-cardputer-project",
        "--no-save",
        "-e",
        "cardputer-adv-anchor",
        "--skip-dependencies",
        "-l",
        "m5stack/M5Cardputer@1.1.1",
        "-l",
        "m5stack/M5Unified@0.2.22",
      ],
    );
  });
});

describe("build command construction", () => {
  test("the ESP32 compile selects only the pinned GFX vendor library and the platform library", () => {
    const manifest = loadToolchain(ROOT);
    const paths = pathsForRoot(ROOT);
    const args = esp32CompileArgs(ROOT, paths, manifest, join(paths.build, "test"), true);
    const libraries = args.flatMap((arg, i) => (arg === "--library" ? [args[i + 1]] : []));
    assert.equal(args.includes("--libraries"), false);
    assert.deepEqual(libraries, [
      join(paths.waveshare, "examples/arduino-v2/libraries/GFX_Library_for_Arduino"),
      join(ROOT, "platform/esp32"),
    ]);
    assert.ok(args.includes(manifest.esp32.fqbn));
    assert.ok(args.includes(join(ROOT, manifest.esp32.sketch)));
  });
});

describe("failure behavior", () => {
  test("all has a stable order and stops at the first failure", () => {
    assert.deepEqual(concreteTargets("all"), ["cardputer", "esp32"]);
    const visited: string[] = [];
    assert.throws(
      () =>
        forEachTarget("all", (target) => {
          visited.push(target);
          throw new Error("first target failed");
        }),
      /first target failed/,
    );
    assert.deepEqual(visited, ["cardputer"]);
  });

  test("the process boundary reports nonzero exits and missing prerequisites", () => {
    const runner = new ProcessRunner();
    assert.throws(() => runner.run(process.execPath, ["-e", "process.exit(7)"], { quiet: true }), /status 7/);
    assert.throws(
      () => runner.run(process.execPath, ["-e", "process.kill(process.pid, 'SIGTERM')"], { quiet: true }),
      /terminated by SIGTERM/,
    );
    assert.throws(
      () => runner.run("anchor-device-command-that-does-not-exist", [], { quiet: true }),
      /Missing prerequisite/,
    );
  });

  test("a stalled simulator is bounded by the process timeout", () => {
    const runner = new ProcessRunner();
    assert.throws(
      () =>
        runner.run(process.execPath, ["-e", "setInterval(() => {}, 1000)"], { quiet: true, timeoutMs: 100 }),
      /timed out after 100 ms/,
    );
  });

  test("CI sentinel refuses source-tree credential files without reading them", () => {
    const root = mkdtempSync(join(tmpdir(), "anchor-device-secrets-test-"));
    try {
      const secret = join(root, "apps/esp32/pulse/secrets.h");
      mkdirSync(dirname(secret), { recursive: true });
      writeFileSync(secret, "this does not need to be valid or read");
      assert.throws(() => assertNoLocalSecrets(root, "esp32"), /refuses local credential files/);
      assert.doesNotThrow(() => assertNoLocalSecrets(root, "cardputer"));
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  test("flint is the imported platform, reached through the app's symlink", () => {
    const manifest = loadToolchain(ROOT);
    assert.doesNotThrow(() => verifyFlint(ROOT, manifest));
    const root = mkdtempSync(join(tmpdir(), "anchor-device-flint-test-"));
    try {
      assert.throws(() => verifyFlint(root, manifest), /flint is missing/);
      mkdirSync(join(root, manifest.cardputer.platformDir), { recursive: true });
      writeFileSync(join(root, manifest.cardputer.platformDir, "flint.ini"), "");
      // What a checkout without symlink support leaves: the link target as a plain file.
      mkdirSync(join(root, manifest.cardputer.project), { recursive: true });
      writeFileSync(join(root, manifest.cardputer.project, "flint"), "../../platform/cardputer");
      assert.throws(() => verifyFlint(root, manifest), /must be a symlink/);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  test("CI sentinel requires the placeholder in the linked firmware", () => {
    const root = mkdtempSync(join(tmpdir(), "anchor-device-binary-test-"));
    try {
      const firmware = join(root, "firmware.bin");
      writeFileSync(firmware, Buffer.from("binary anchor-ci-compile-placeholder binary"));
      assert.doesNotThrow(() => assertSentinelBinary(firmware));
      writeFileSync(firmware, Buffer.from("network code was compiled out"));
      assert.throws(() => assertSentinelBinary(firmware), /compile sentinel is absent/);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
