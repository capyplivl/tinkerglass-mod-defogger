// Host tests: the mod (driver.c) built for this machine with tinkerglass's SDK. Run from a tinkerglass
// checkout (TINKERGLASS, default ../tinkerglass), Linux with cc:
//   pnpm exec tsx --test ../tinkerglass-mod-defogger/test/defogger.test.ts
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { after, test } from "node:test";
import { fileURLToPath } from "node:url";

const MOD = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const TG = resolve(process.env.TINKERGLASS ?? join(MOD, "../tinkerglass"));
const TMP = mkdtempSync(join(tmpdir(), "defogger-"));
const FLAGS = ["-DTG_HOST", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-Wall", "-Wextra", "-Wno-format-truncation", "-std=gnu11",
  "-I", join(TG, "device/sdk"), "-I", join(TG, "device/runtime/common")];
after(() => rmSync(TMP, { recursive: true, force: true }));

function run(name: string, extra: string[] = []) {
  const bin = join(TMP, name), dir = join(TMP, `${name}.d`);
  for (const d of ["run", "data"]) mkdirSync(join(dir, d), { recursive: true });
  execFileSync("cc", [...FLAGS, ...extra, "-rdynamic", "-o", bin, join(MOD, "test", `${name}.c`), "-ldl", "-lpthread"], { stdio: "inherit" });
  return spawnSync(bin, [dir], { encoding: "utf8" });
}

test("always on, last setting, stock, by hand, a switch that fails, a UI that stops", () => {
  const p = run("driver");
  assert.equal(p.status, 0, p.stdout + p.stderr);
  assert.match(p.stdout, /defogger ok/);
});

test("a UI without DJI's switch is not touched", () => {
  const p = run("missing");
  assert.equal(p.status, 0, p.stdout + p.stderr);
  assert.match(p.stdout, /not found: doing nothing/);
});
