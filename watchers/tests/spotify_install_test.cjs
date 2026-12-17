const assert = require("node:assert/strict");
const { spawnSync } = require("node:child_process");
const {
  existsSync,
  lstatSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readlinkSync,
  realpathSync,
  rmSync,
  writeFileSync
} = require("node:fs");
const { tmpdir } = require("node:os");
const { join } = require("node:path");
const { test } = require("node:test");

const spotifyDir = join(__dirname, "..", "spotify");
const installer = join(spotifyDir, "install.sh");

function runInstaller(configDir) {
  return spawnSync("bash", [installer], {
    encoding: "utf8",
    env: { ...process.env, SPICETIFY_CONFIG: configDir }
  });
}

test("install.sh links the extension and app idempotently and refuses to replace user files", () => {
  const configDir = mkdtempSync(join(tmpdir(), "spicetify-install-"));
  try {
    const first = runInstaller(configDir);
    assert.equal(first.status, 0, first.stderr);

    const extension = join(configDir, "Extensions", "watchers-sync.js");
    const customApp = join(configDir, "CustomApps", "watchers-discovery");
    assert.ok(lstatSync(extension).isSymbolicLink());
    assert.equal(
      realpathSync(readlinkSync(extension)),
      realpathSync(join(spotifyDir, "Extensions", "watchers-sync.js"))
    );
    assert.ok(lstatSync(customApp).isSymbolicLink());
    assert.equal(
      realpathSync(readlinkSync(customApp)),
      realpathSync(join(spotifyDir, "CustomApps", "watchers-discovery"))
    );

    const second = runInstaller(configDir);
    assert.equal(second.status, 0, second.stderr);
    assert.equal((second.stdout.match(/: unchanged/g) || []).length, 2);

    rmSync(extension);
    writeFileSync(extension, "// user copy\n");
    const third = runInstaller(configDir);
    assert.notEqual(third.status, 0);
    assert.match(third.stderr, /Refusing to replace existing non-symlink/);
    assert.equal(readFileSync(extension, "utf8"), "// user copy\n");
  } finally {
    rmSync(configDir, { recursive: true, force: true });
  }
});

test("launch reconciliation only invokes setup for a replaced or incomplete client", () => {
  const dir = mkdtempSync(join(tmpdir(), "spicetify-reconcile-"));
  const config = join(dir, "config-xpui.ini");
  const apps = join(dir, "client", "Apps");
  const spa = join(apps, "xpui.spa");
  const build = "1.3.12.2781.g1dd5c2566d12";
  const log = join(dir, "make.log");
  const setup = join(dir, "make");
  const route = join(apps, "xpui", "spicetify-routes-watchers-discovery.js");
  const writeConfig = version => writeFileSync(config, `[Setting]\nspotify_path = ${join(dir, "client")}\n[Backup]\nversion = ${version}\n`);
  const reconcile = () => spawnSync("bash", [join(spotifyDir, "manage.sh"), "reconcile"], {
    encoding: "utf8",
    env: { ...process.env, PATH: `${dir}:${process.env.PATH}`, SPICETIFY_CONFIG: dir, SPICETIFY_STATE: dir, SETUP_LOG: log }
  });
  try {
    mkdirSync(join(apps, "xpui", "extensions"), { recursive: true });
    writeFileSync(join(apps, "..", "spotify"), `#!/bin/bash\nprintf 'Spotify version %s\\n' '${build}'\n`, { mode: 0o755 });
    writeFileSync(join(dir, "xpui.spa"), "backup");
    writeFileSync(join(apps, "xpui", "extensions", "watchers-sync.js"), "extension");
    writeFileSync(route, "route");
    writeFileSync(setup, '#!/bin/bash\nprintf "%s %s\\n" "$SPOTIFY_LAUNCH_RECONCILE" "${!#}" >>"$SETUP_LOG"\n', { mode: 0o755 });
    writeConfig(build);
    assert.equal(reconcile().status, 0);
    assert.equal(existsSync(log), false);

    writeConfig("1.3.8.620.gabcd");
    assert.equal(reconcile().status, 0);
    writeConfig(build);
    writeFileSync(spa, "reinstalled package");
    assert.equal(reconcile().status, 0);
    rmSync(spa);
    rmSync(route);
    assert.equal(reconcile().status, 0);
    assert.equal(readFileSync(log, "utf8"), "1 install-spotify\n".repeat(3));

    writeFileSync(setup, "#!/bin/bash\nexit 2\n");
    const failed = reconcile();
    assert.equal(failed.status, 1);
    assert.match(failed.stderr, /Spotify patch setup failed.*make -C watchers install-spotify/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test("the custom app manifest references files that exist in the checkout", () => {
  const appDir = join(spotifyDir, "CustomApps", "watchers-discovery");
  assert.ok(existsSync(join(appDir, "index.js")));
  assert.ok(existsSync(join(appDir, "style.css")));

  const manifest = JSON.parse(readFileSync(join(appDir, "manifest.json"), "utf8"));
  assert.ok(Array.isArray(manifest.subfiles) && manifest.subfiles.length > 0);
  for (const subfile of manifest.subfiles) {
    assert.ok(existsSync(join(appDir, subfile)), subfile);
  }
});
