import assert from "node:assert/strict";
import { cp, mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { build, buildEntries, discoverScripts, scriptDependencies, splitHeader, versionStandalone } from "../build.mjs";

const root = fileURLToPath(new URL("..", import.meta.url));
const source = path => readFile(join(root, path), "utf8");

test("each app-owned userscript has an explicit, resolvable dependency list", async () => {
  const scripts = await discoverScripts();
  assert.ok(scripts.length > 0);
  for (const file of scripts) {
    const text = await source(`src/${file}`);
    const dependencies = scriptDependencies(text);
    assert.ok(text.includes("@version"), `${file} needs a source version`);
    for (const dependency of dependencies) await source(dependency);
  }
});

test("the builder emits independent bundles in declared dependency order", async t => {
  const temporary = await mkdtemp(join(tmpdir(), "apps-userscripts-"));
  t.after(() => rm(temporary, { recursive: true, force: true }));
  const sourceDirectory = join(temporary, "source");
  const outputDirectory = join(temporary, "output");
  await mkdir(sourceDirectory, { recursive: true });
  await Promise.all(["src", "libs", "modules"].map(name =>
    cp(join(root, name), join(sourceDirectory, name), { recursive: true })));
  await writeFile(join(sourceDirectory, "libs", "new-feature.js"), "new-feature-dependency();");
  await writeFile(
    join(sourceDirectory, "src", "new-feature.user.js"),
    "// ==UserScript==\n// @version 1.0.0\n// @bundle-dependency libs/new-feature.js\n// ==/UserScript==\nnew-feature();"
  );

  const outputs = await build({ sourceDirectory, outputDirectory });
  assert.equal(outputs.length, (await discoverScripts(join(sourceDirectory, "src"))).length);
  for (const output of outputs) {
    const name = output.split("/").at(-1);
    assert.equal(await readFile(join(outputDirectory, "standalone", name), "utf8"), await readFile(output, "utf8"));
  }
  const newFeature = await readFile(join(outputDirectory, "new-feature.user.js"), "utf8");
  assert.ok(newFeature.indexOf("new-feature-dependency") < newFeature.indexOf("new-feature();"));
  const output = outputs.find(path => path.endsWith("imdb-watchlist.user.js"));
  const before = await readFile(output, "utf8");
  const infoBefore = await stat(output);
  await build({ sourceDirectory, outputDirectory });
  assert.equal(await readFile(output, "utf8"), before);
  assert.equal((await stat(output)).ino, infoBefore.ino);

  const imdb = join(sourceDirectory, "src", "imdb-watchlist.user.js");
  await writeFile(imdb, (await readFile(imdb, "utf8")).replace("IMDb Shared Watchlist Quick Actions", "IMDb Test Update"));
  await build({ sourceDirectory, outputDirectory });
  const updated = await readFile(output, "utf8");
  assert.match(updated, /IMDb Test Update/);
  assert.equal(await readFile(join(outputDirectory, "standalone", "imdb-watchlist.user.js"), "utf8"), updated);
  assert.equal((await readdir(outputDirectory)).some(name => name.endsWith(".tmp")), false);
});

test("rebuild removes stale and deleted bundles while preserving unrelated files", async t => {
  const temporary = await mkdtemp(join(tmpdir(), "apps-userscripts-stale-"));
  t.after(() => rm(temporary, { recursive: true, force: true }));
  const sourceDirectory = join(temporary, "source");
  const outputDirectory = join(temporary, "output");
  await mkdir(join(sourceDirectory, "src"), { recursive: true });
  const script = name => `// ==UserScript==\n// @name ${name}\n// @version 1.0.0\n// ==/UserScript==\nconsole.log("${name}");\n`;
  await writeFile(join(sourceDirectory, "src", "keep.user.js"), script("keep"));
  await writeFile(join(sourceDirectory, "src", "removed.user.js"), script("removed"));

  await build({ sourceDirectory, outputDirectory });
  await mkdir(join(outputDirectory, "standalone"), { recursive: true });
  await writeFile(join(outputDirectory, "stale.user.js"), "stale");
  await writeFile(join(outputDirectory, "standalone", "stale.user.js"), "stale");
  await writeFile(join(outputDirectory, "keep.txt"), "keep");
  await writeFile(join(outputDirectory, "standalone", "keep.txt"), "keep");
  await rm(join(sourceDirectory, "src", "removed.user.js"));

  const outputs = await build({ sourceDirectory, outputDirectory });
  assert.deepEqual(outputs.map(path => path.split("/").at(-1)), ["keep.user.js"]);
  for (const directory of [outputDirectory, join(outputDirectory, "standalone")]) {
    const names = (await readdir(directory)).sort();
    assert.ok(names.includes("keep.user.js"), `${directory}: ${names}`);
    assert.ok(names.includes("keep.txt"), `${directory}: ${names}`);
    assert.ok(!names.includes("removed.user.js"), `${directory}: ${names}`);
    assert.ok(!names.includes("stale.user.js"), `${directory}: ${names}`);
  }
});

test("the shared bundler keeps declared dependencies ahead of the entry source", async t => {
  const temporary = await mkdtemp(join(tmpdir(), "apps-userscripts-order-"));
  t.after(() => rm(temporary, { recursive: true, force: true }));
  const sourceDirectory = join(temporary, "source");
  const outputDirectory = join(temporary, "output");
  await mkdir(sourceDirectory, { recursive: true });
  await writeFile(join(sourceDirectory, "first.js"), "first-dependency();");
  await writeFile(join(sourceDirectory, "second.js"), "second-dependency();");
  await writeFile(join(sourceDirectory, "entry.js"), "// ==UserScript==\n// @version 1.0.0\n// ==/UserScript==\nentry-source();");
  const [output] = await buildEntries({
    entries: [{ name: "ordered.user.js", sourceFile: "entry.js", dependencies: ["first.js", "second.js"] }],
    sourceDirectory,
    outputDirectory
  });
  const bundle = await readFile(output, "utf8");
  assert.ok(bundle.indexOf("first-dependency") < bundle.indexOf("second-dependency"));
  assert.ok(bundle.indexOf("second-dependency") < bundle.indexOf("entry-source"));
});

test("generated dependencies override checked-in files while other dependencies fall back", async t => {
  const temporary = await mkdtemp(join(tmpdir(), "apps-userscripts-generated-dependency-"));
  t.after(() => rm(temporary, { recursive: true, force: true }));
  const sourceDirectory = join(temporary, "source");
  const dependencyDirectory = join(temporary, "generated");
  const outputDirectory = join(temporary, "output");
  await mkdir(join(sourceDirectory, "libs"), { recursive: true });
  await mkdir(join(dependencyDirectory, "libs"), { recursive: true });
  await writeFile(join(sourceDirectory, "entry.js"), "// ==UserScript==\n// @version 1.0.0\n// ==/UserScript==\nentry();");
  await writeFile(join(sourceDirectory, "libs", "watchlist-api.js"), "stale-api();");
  await writeFile(join(sourceDirectory, "libs", "fallback.js"), "checked-in-dependency();");
  await writeFile(join(dependencyDirectory, "libs", "watchlist-api.js"), "generated-api();");

  const [output] = await buildEntries({
    entries: [{
      name: "generated.user.js",
      sourceFile: "entry.js",
      dependencies: ["libs/watchlist-api.js", "libs/fallback.js"]
    }],
    sourceDirectory,
    dependencyDirectory,
    outputDirectory
  });

  const bundle = await readFile(output, "utf8");
  assert.match(bundle, /generated-api\(\);/);
  assert.match(bundle, /checked-in-dependency\(\);/);
  assert.doesNotMatch(bundle, /stale-api\(\);/);
});

test("duplicate entry names fail before any bundle is written", async t => {
  const temporary = await mkdtemp(join(tmpdir(), "apps-userscripts-"));
  t.after(() => rm(temporary, { recursive: true, force: true }));
  const sourceDirectory = join(temporary, "source");
  const outputDirectory = join(temporary, "output");
  await mkdir(sourceDirectory, { recursive: true });
  await Promise.all(["src", "libs", "modules"].map(name =>
    cp(join(root, name), join(sourceDirectory, name), { recursive: true })));
  const nested = join(sourceDirectory, "src", "duplicate");
  await mkdir(nested, { recursive: true });
  await cp(join(sourceDirectory, "src", "imdb-watchlist.user.js"), join(nested, "imdb-watchlist.user.js"));
  await assert.rejects(build({ sourceDirectory, outputDirectory }), /Duplicate userscript filename/);
  await assert.rejects(readdir(outputDirectory));
});

test("bundle versions reject missing and overlong source versions", () => {
  for (const version of ["", "// @version 1.2.3.4\n"]) {
    const bundle = `// ==UserScript==\n${version}// ==/UserScript==\nrun();`;
    assert.throws(() => versionStandalone(bundle, null), /numeric @version with up to three components/);
  }
});

test("bundle dependency metadata rejects traversal and duplicate dependencies", () => {
  const header = dependencies => `// ==UserScript==\n${dependencies}\n// ==/UserScript==`;
  assert.throws(() => scriptDependencies(header("// @bundle-dependency ../private.js")), /Invalid/);
  assert.throws(() => scriptDependencies(header(
    "// @bundle-dependency libs/shared.js\n// @bundle-dependency libs/shared.js"
  )), /Duplicate/);
});

test("bundle version advances for changed output and remains stable on rebuild", () => {
  const initial = "// ==UserScript==\n// @version 1.0.0\n// ==/UserScript==\nfirst();";
  const edited = initial.replace("first", "second");
  const next = versionStandalone(edited, initial, 100);
  assert.match(next, /@version 1\.0\.0\.100/);
  assert.equal(versionStandalone(edited, next, 200), next);
  assert.equal(splitHeader(next)?.match(/@version\s+([\d.]+)/)?.[1], "1.0.0.100");
});
