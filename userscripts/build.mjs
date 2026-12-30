import { randomUUID } from "node:crypto";
import { readFile, readdir, mkdir, rename, rm, writeFile } from "node:fs/promises";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const root = dirname(fileURLToPath(import.meta.url));
const HEADER = /^\/\/ ==UserScript==[\s\S]*?^\/\/ ==\/UserScript==/m;
const VERSION = /^(\/\/[^\S\r\n]*@version[^\S\r\n]+)(\d+(?:\.\d+){0,3})(?=[^\S\r\n]*\r?$)/m;

const music = name => `modules/music-stream/${name}.js`;

// Every app-owned entry has an explicit, ordered dependency list.
export const SCRIPT_DEPENDENCIES = Object.freeze({
  "imdb-watchlist.user.js": ["libs/core-utils.js", "libs/dom-utils.js", "libs/api-client.js", "libs/watchlist-api.js", "libs/ui-components.js"],
  "music-stream-saver.user.js": ["libs/dom-utils.js", ...["music-db", "music-sync", "spotidown", "spotify-dom", "track-matcher", "styles"].map(music)],
  "watchers-status.user.js": ["libs/watchers-music.js"],
  "youtube-subscriptions.user.js": ["libs/youtube-tracker.js"]
});

export async function discoverScripts(directory = join(root, "src")) {
  const entries = await readdir(directory, { withFileTypes: true });
  const files = [];
  for (const entry of entries) {
    if (entry.isDirectory()) {
      const nested = await discoverScripts(join(directory, entry.name));
      files.push(...nested.map(file => join(entry.name, file)));
    } else if (entry.isFile() && /\.(?:user|userscript)\.js$/.test(entry.name)) {
      files.push(entry.name);
    }
  }
  return files.sort();
}

export function splitHeader(source) {
  return source.match(HEADER)?.[0] ?? null;
}

export function renderStandalone(header, libraries, source) {
  if (!libraries) return source;
  if (!header) return `${libraries}\n;\n${source}`;
  return `${header}\n\n${libraries}\n;\n${source.replace(header, "").trimStart()}`;
}

function versionParts(version) {
  const [major = 0, minor = 0, patch = 0, revision = 0] = version.split(".").map(Number);
  return [major, minor, patch, revision];
}

export function versionStandalone(standalone, current, now = Date.now()) {
  const header = splitHeader(standalone);
  const version = header?.match(VERSION)?.[2];
  if (!version || version.split(".").length > 3) {
    throw new Error("A userscript source needs a numeric @version with up to three components");
  }

  const authored = versionParts(version);
  const previousVersion = current && splitHeader(current)?.match(VERSION)?.[2];
  const previous = versionParts(previousVersion || "0");
  const authoredIsNewer = (authored[0] - previous[0] || authored[1] - previous[1] || authored[2] - previous[2]) > 0;
  const withVersion = value => standalone.replace(header, () =>
    header.replace(VERSION, (_, prefix) => `${prefix}${value}`));

  if (!authoredIsNewer && previousVersion && current === withVersion(previousVersion)) return current;
  const base = (authoredIsNewer ? authored : previous).slice(0, 3);
  const revision = Math.max(now, previous[3] + 1);
  return withVersion([...base, revision].join("."));
}

async function replaceBundle(path, contents) {
  const temporary = `${path}.${randomUUID()}.tmp`;
  try {
    await writeFile(temporary, contents);
    await rename(temporary, path);
  } finally {
    await rm(temporary, { force: true });
  }
}

export async function buildEntries({
  entries,
  sourceDirectory,
  dependencyDirectory = sourceDirectory,
  outputDirectory,
  standaloneDirectory = join(outputDirectory, "standalone")
}) {
  sourceDirectory = resolve(sourceDirectory);
  dependencyDirectory = resolve(dependencyDirectory);
  outputDirectory = resolve(outputDirectory);
  standaloneDirectory = resolve(standaloneDirectory);
  const readSource = file => readFile(join(sourceDirectory, file), "utf8");
  const readDependency = async file => {
    try {
      return await readFile(join(dependencyDirectory, file), "utf8");
    } catch (error) {
      if (error.code !== "ENOENT" || dependencyDirectory === sourceDirectory) throw error;
      return readFile(join(sourceDirectory, file), "utf8");
    }
  };
  const names = new Set();
  for (const entry of entries) {
    if (!/^[\w.-]+\.js$/.test(entry.name)) throw new Error(`Invalid userscript output name: ${entry.name}`);
    if (names.has(entry.name)) throw new Error(`Duplicate userscript filename ${entry.name}`);
    names.add(entry.name);
  }

  await mkdir(outputDirectory, { recursive: true });
  await mkdir(standaloneDirectory, { recursive: true });
  const outputs = [];
  for (const { name, sourceFile, dependencies } of entries) {
    const source = await readSource(sourceFile);
    const libraries = (await Promise.all(dependencies.map(readDependency))).join("\n;\n");
    let standalone = renderStandalone(splitHeader(source), libraries, source);
    const output = join(outputDirectory, name);
    const current = await readFile(output, "utf8").catch(error => {
      if (error.code === "ENOENT") return null;
      throw error;
    });
    standalone = versionStandalone(standalone, current);
    if (current !== standalone) await replaceBundle(output, standalone);
    await writeFile(join(standaloneDirectory, name), standalone);
    outputs.push(output);
  }
  return outputs;
}

export async function build({
  sourceDirectory = root,
  dependencyDirectory = sourceDirectory,
  outputDirectory = join(root, "dist"),
  standaloneDirectory = join(outputDirectory, "standalone")
} = {}) {
  sourceDirectory = resolve(sourceDirectory);
  dependencyDirectory = resolve(dependencyDirectory);
  outputDirectory = resolve(outputDirectory);
  const sources = await discoverScripts(join(sourceDirectory, "src"));
  const byName = new Map();
  for (const source of sources) {
    const name = basename(source);
    if (byName.has(name)) throw new Error(`Duplicate userscript filename ${name}`);
    if (!SCRIPT_DEPENDENCIES[name]) throw new Error(`No dependency list for ${name}`);
    byName.set(name, join("src", source));
  }
  if (byName.size !== Object.keys(SCRIPT_DEPENDENCIES).length) {
    const missing = Object.keys(SCRIPT_DEPENDENCIES).filter(name => !byName.has(name));
    throw new Error(`Configured userscript sources are missing: ${missing.join(", ")}`);
  }
  const entries = [...byName].map(([name, sourceFile]) => ({
    name,
    sourceFile,
    dependencies: SCRIPT_DEPENDENCIES[name]
  }));
  const outputs = await buildEntries({
    entries,
    sourceDirectory,
    dependencyDirectory,
    outputDirectory,
    standaloneDirectory
  });
  console.log(`Built ${outputs.length} app userscript bundles in ${outputDirectory}.`);
  return outputs;
}

const invoked = process.argv[1] && pathToFileURL(process.argv[1]).href === import.meta.url;
if (invoked) {
  const outputDirectory = process.argv[2] ? resolve(process.argv[2]) : join(root, "dist");
  const dependencyDirectory = process.env.USERSCRIPT_DEPENDENCY_DIRECTORY
    ? resolve(process.env.USERSCRIPT_DEPENDENCY_DIRECTORY)
    : root;
  await build({ outputDirectory, dependencyDirectory });
}
