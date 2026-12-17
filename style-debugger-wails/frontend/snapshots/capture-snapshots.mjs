// Captures the Svelte fixtures at the canvases the C++ style publishes.
//
// `apps/style-debugger/tests/component_items_snapshot_test.cpp` photographs one
// control at a time and writes each item's size to `items.txt`;
// `gallery_snapshot_test.cpp` photographs each gallery tab at 1200x1000. This
// script renders the matching Svelte fixture at the same canvas with Playwright
// and writes one PNG per reference, so the Python comparators can diff the port
// against the style with the same budget the QML and Slint ports use.
//
//   node snapshots/capture-snapshots.mjs items
//   node snapshots/capture-snapshots.mjs tabs
//   SNAPSHOT_ITEMS_OUT=/tmp/items node snapshots/capture-snapshots.mjs items
//
// The browser is the machine's Chrome (playwright-core downloads nothing). Set
// CHROME_PATH to pin another executable, or PLAYWRIGHT_CHANNEL to another
// installed Chromium channel.

import { existsSync, mkdirSync, mkdtempSync, readFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

import { chromium } from "playwright-core";
import { createServer } from "vite";

const SNAPSHOTS_DIR = path.dirname(fileURLToPath(import.meta.url));
const FRONTEND_DIR = path.dirname(SNAPSHOTS_DIR);
const APP_ROOT = path.resolve(FRONTEND_DIR, "../..");
const ITEMS_DIR = path.join(APP_ROOT, "tests", "snapshots", "style-debugger", "items");
const MANIFEST = path.join(ITEMS_DIR, "items.txt");
const FONT_DIR = path.join(APP_ROOT, "libs", "common-qt", "tests", "snapshots", "fonts");

// The C++ gallery photographs each tab page on this canvas; the PySide6
// gallery uses the same numbers.
const TAB_CANVAS = { width: 1200, height: 1000 };
const TABS = [
  { id: "standard-widgets", page: "standard" },
  { id: "views-delegates", page: "views" },
  { id: "common-components", page: "components" },
  { id: "dialogs-toasts", page: "dialogs" },
  { id: "ratings-meters", page: "ratings" },
  { id: "theme-contrast", page: "theme" },
  { id: "editor-syntax", page: "editor" },
];

// Screens with no C++ reference, captured as Wails-owned baselines. The shell
// is the default session's window size; the matrix tab uses the gallery canvas.
// Dialogs portal to the body, so those entries capture the whole viewport
// rather than a canvas element.
const DIALOG_CANVAS = { width: 1200, height: 800 };
const POPUP_CANVAS = { width: 900, height: 500 };
const DIALOGS = [
  "theme-editor",
  "issues-dialog",
  "component-debug",
  "error-details",
  "shortcut-help",
  "ui-settings",
  "color-picker",
  "preview-dialog",
  "settings-dialog",
  "issues-empty",
  "dialog-basic",
];
// Each popup is opened with the gesture a user uses, after the harness mounts.
const POPUPS = [
  { id: "menu-popup", popup: "menu", action: "menu" },
  { id: "combo-popup", popup: "combo-popup", action: "combo" },
  { id: "tooltip", popup: "tooltip", action: "tooltip" },
  { id: "context-menu", popup: "context-menu", action: "context-menu" },
  { id: "toasts", popup: "toasts" },
  { id: "table-combo", popup: "table-combo" },
  { id: "table-edit", popup: "table-edit", action: "datatable-edit" },
];
const WAILS = [
  { id: "gallery-shell", width: 1440, height: 920, query: "view=shell&w=1440&h=920" },
  {
    id: "menubar-file",
    width: 1440,
    height: 920,
    query: "view=shell&w=1440&h=920",
    viewportShot: true,
    action: "menubar",
  },
  {
    id: "menubar-edit",
    width: 1440,
    height: 920,
    query: "view=shell&w=1440&h=920",
    viewportShot: true,
    action: "menubar-edit",
  },
  {
    id: "window-maximized",
    width: 1440,
    height: 920,
    query: "view=shell&w=1440&h=920",
    viewportShot: true,
    action: "maximize",
  },
  { id: "matrix", width: 1200, height: 1000, query: "tab=matrix&w=1200&h=1000" },
  ...DIALOGS.map((modal) => ({
    id: modal,
    ...DIALOG_CANVAS,
    query: `view=modal&modal=${modal}`,
    viewportShot: true,
  })),
  {
    id: "settings-advanced",
    ...DIALOG_CANVAS,
    query: "view=modal&modal=settings-dialog",
    viewportShot: true,
    action: "settings-advanced",
  },
  ...POPUPS.map(({ id, popup, action }) => ({
    id,
    ...POPUP_CANVAS,
    query: `view=popup&popup=${popup}&w=${POPUP_CANVAS.width}&h=${POPUP_CANVAS.height}`,
    viewportShot: true,
    action,
  })),
];

// The item references are rasterized with Atkinson Hyperlegible Next at the
// theme's 13px base. The font is loaded from the repository's copy rather than
// from whatever the host has installed, so the harness runs on a bare machine.
const UI_FONTS = [
  { file: "AtkinsonHyperlegibleNext-Regular.ttf", weight: 400 },
  { file: "AtkinsonHyperlegibleNext-Bold.ttf", weight: 700 },
];

// The C++ editor snapshot pins DejaVu Sans Mono, which it expects installed by
// CI rather than bundled. Load the same face when the host has it so the editor
// tab is not measured against a fallback.
const MONO_FONTS = [
  "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
  "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
];

const NO_ANIMATION = `*, *::before, *::after {
  transition: none !important;
  animation: none !important;
}`;

// The C++ references rasterize with grayscale antialiasing (the style's
// NoSubpixelAntialias strategy). Chrome's LCD text colours every glyph edge and
// would make the comparison measure the rasterizer rather than the painter.
const LAUNCH_ARGS = [
  "--disable-lcd-text",
  "--disable-font-subpixel-positioning",
  // Headless Chrome otherwise paints overlay scroll bars that exist only while
  // scrolling, so `::-webkit-scrollbar` would never reach the capture.
  "--disable-features=OverlayScrollbar",
];

function readManifest() {
  return readFileSync(MANIFEST, "utf8")
    .split("\n")
    .map((line) => line.trim())
    .filter(Boolean)
    .map((line) => {
      const [id, width, height] = line.split(/\s+/);
      return { id, width: Number(width), height: Number(height) };
    });
}

function fontStyles(fonts) {
  return fonts
    .map(({ file, weight }) => {
      const data = readFileSync(file).toString("base64");
      return `@font-face {
      font-family: "Atkinson Hyperlegible Next";
      src: url(data:font/ttf;base64,${data}) format("truetype");
      font-weight: ${weight};
      font-style: normal;
      font-display: block;
    }`;
    })
    .join("\n");
}

function monoFontStyles() {
  return MONO_FONTS.filter((file) => existsSync(file))
    .map((file) => {
      const data = readFileSync(file).toString("base64");
      return `@font-face {
      font-family: "DejaVu Sans Mono";
      src: url(data:font/ttf;base64,${data}) format("truetype");
      font-weight: 400;
      font-style: normal;
      font-display: block;
    }`;
    })
    .join("\n");
}

async function launchChrome() {
  if (process.env.CHROME_PATH) {
    return chromium.launch({
      executablePath: process.env.CHROME_PATH,
      headless: true,
      args: LAUNCH_ARGS,
      ignoreDefaultArgs: ["--hide-scrollbars"],
    });
  }
  const channel = process.env.PLAYWRIGHT_CHANNEL || "chrome";
  try {
    return await chromium.launch({
      channel,
      headless: true,
      args: LAUNCH_ARGS,
      ignoreDefaultArgs: ["--hide-scrollbars"],
    });
  } catch (error) {
    throw new Error(
      `could not launch "${channel}". Install Google Chrome, set CHROME_PATH to ` +
        `another Chromium executable, or set PLAYWRIGHT_CHANNEL to an installed channel.\n` +
        `${error instanceof Error ? error.message : String(error)}`,
    );
  }
}

const target = process.argv[2] ?? "items";
if (!["items", "tabs", "wails"].includes(target)) {
  throw new Error(`unknown target "${target}"; expected "items", "tabs" or "wails"`);
}

const entries =
  target === "items"
    ? readManifest().map(({ id, width, height }) => ({
        id,
        width,
        height,
        query: `item=${encodeURIComponent(id)}&w=${width}&h=${height}`,
      }))
    : target === "wails"
      ? WAILS.map((entry) => ({
          ...entry,
          // The shell waits for the lazily loaded first gallery page, not just
          // the status bar, so the baseline never captures the loading state.
          readyText:
            entry.id === "gallery-shell" ||
            entry.id === "menubar-file" ||
            entry.id === "menubar-edit" ||
            entry.id === "window-maximized"
              ? "QPushButton & SmallButton Variants"
              : undefined,
        }))
      : TABS.map(({ id, page }) => ({
          id,
          width: TAB_CANVAS.width,
          height: TAB_CANVAS.height,
          query: `tab=${encodeURIComponent(page)}&w=${TAB_CANVAS.width}&h=${TAB_CANVAS.height}`,
        }));

const output =
  process.env.SNAPSHOT_ITEMS_OUT || mkdtempSync(path.join(tmpdir(), "commonui-wails-items-"));
mkdirSync(output, { recursive: true });

const server = await createServer({
  root: FRONTEND_DIR,
  configFile: path.join(FRONTEND_DIR, "vite.config.ts"),
  logLevel: "error",
  server: { port: 0, strictPort: false },
});

let browser;
try {
  await server.listen();
  const base = server.resolvedUrls?.local[0];
  if (!base) {
    throw new Error("the Vite dev server did not report a local URL");
  }

  browser = await launchChrome();
  const context = await browser.newContext({
    viewport: { width: 1400, height: 1100 },
    deviceScaleFactor: 1,
    locale: "en-US",
    reducedMotion: "reduce",
  });
  const page = await context.newPage();
  page.on("pageerror", (error) => {
    process.stderr.write(`page error: ${error.stack || error.message}\n`);
  });
  page.on("console", (message) => {
    if (message.type() === "error") {
      process.stderr.write(`console error: ${message.text()}\n`);
    }
  });
  const uiFonts = fontStyles(
    UI_FONTS.map(({ file, weight }) => ({ file: path.join(FONT_DIR, file), weight })),
  );
  const monoFonts = target === "tabs" ? monoFontStyles() : "";

  for (const { id, width, height, query, readyText, viewportShot, action } of entries) {
    await page.setViewportSize(
      viewportShot ? { width, height } : { width: width + 100, height: height + 100 },
    );
    await page.goto(`${base}snapshots.html?${query}`, { waitUntil: "load" });
    await page.addStyleTag({ content: uiFonts });
    if (monoFonts) {
      await page.addStyleTag({ content: monoFonts });
    }
    await page.addStyleTag({ content: NO_ANIMATION });
    await page.waitForFunction(() => document.fonts.check('13px "Atkinson Hyperlegible Next"'));
    if (monoFonts) {
      await page.waitForFunction(() => document.fonts.check('13px "DejaVu Sans Mono"'));
    }
    await page.evaluate(() => {
      if (document.activeElement instanceof HTMLElement) {
        document.activeElement.blur();
      }
    });
    // Keep the pointer off every canvas, so no control is captured hovered.
    if (viewportShot) {
      await page.mouse.move(width - 2, height - 2);
    } else {
      await page.mouse.move(width + 80, height + 80);
    }
    // Two frames settle the mounted tree; the fixtures resolve immediately, but
    // the gallery pages derive their layout in an effect.
    await page.evaluate(
      () => new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve))),
    );
    if (readyText) {
      await page.waitForFunction(
        (text) => document.body.innerText.includes(text),
        readyText,
        { timeout: 10_000 },
      );
    }
    if (action === "menu") {
      await page.locator('[aria-label="Popup menu"]').click();
    } else if (action === "combo") {
      await page.locator('[aria-label="Popup combo"]').click();
    } else if (action === "tooltip") {
      await page.locator("[data-tooltip-trigger]").hover();
    } else if (action === "context-menu") {
      await page.locator(".ctx-target").click({ button: "right" });
    } else if (action === "menubar") {
      await page
        .locator('[aria-label="Menu bar"]')
        .getByRole("button", { name: "File" })
        .click();
    } else if (action === "settings-advanced") {
      await page.getByRole("tab", { name: "Advanced" }).click();
    } else if (action === "menubar-edit") {
      await page
        .locator('[aria-label="Menu bar"]')
        .getByRole("button", { name: "Edit" })
        .click();
    } else if (action === "maximize") {
      await page.locator('[aria-label="Maximize window"]').click();
      await page.locator('.cui-window-chrome[data-maximized="true"]').waitFor();
    } else if (action === "datatable-edit") {
      await page.locator('.cui-table__cell[data-editable="true"]').first().dblclick();
    }
    if (action) {
      // Let the portal mount and the zero-delay tooltip fire; CSS transitions
      // are already disabled.
      await page.waitForTimeout(200);
      await page.evaluate(
        () => new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve))),
      );
    }

    const file = path.join(output, `${id}.png`);
    mkdirSync(path.dirname(file), { recursive: true });
    if (viewportShot) {
      await page.screenshot({ path: file, animations: "disabled" });
      process.stdout.write(`rendered ${id} at the ${width}x${height} viewport\n`);
    } else {
      const canvas = page.locator(".snapshot-canvas");
      let box;
      try {
        box = await canvas.boundingBox({ timeout: 10_000 });
      } catch (error) {
        process.stderr.write(`\n${id}: the harness did not mount. Body:\n`);
        process.stderr.write((await page.content()).slice(0, 2000) + "\n");
        throw error;
      }
      if (!box || box.width !== width || box.height !== height) {
        throw new Error(
          `${id}: canvas is ${box?.width ?? 0}x${box?.height ?? 0}, reference is ${width}x${height}`,
        );
      }

      await canvas.screenshot({ path: file, animations: "disabled" });
      process.stdout.write(`rendered ${id} at ${width}x${height}\n`);
    }
  }

  process.stdout.write(`${target} written to ${output}\n`);
} finally {
  await browser?.close().catch(() => {});
  await server.close();
}
