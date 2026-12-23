import { describe, expect, it } from "vitest";
import {
  findHighlightSpans,
  getTagStyle,
  parseHexColor,
  tintedSurface,
  toCssRgba,
  toHexString,
} from "../src/lib/utilities/color";
import {
  formatScore,
  scoreFill,
  scoreInk,
  withinBudget,
} from "../src/lib/utilities/metrics";
import {
  cloneThemeConfig,
  currentScoreColor,
  currentTagStyle,
  defaultThemeConfig,
  diffThemeConfigs,
  themeColor,
  themeStore,
} from "../src/lib/utilities/theme.svelte";
import { cssVar, tokens } from "../src/lib/tokens/tokens";

describe("color utilities", () => {
  it("parses and formats hex inputs", () => {
    expect(parseHexColor("#abc")).toBe("#AABBCC");
    expect(parseHexColor("0x112233")).toBe("#112233");
    expect(parseHexColor("accent #ff0080ff")).toBe("#FF0080");
    expect(parseHexColor("not a color")).toBeNull();
    expect(toHexString("#123456")).toBe("#123456");
    expect(toCssRgba("#112233", 128)).toMatch(/^rgba\(17, 34, 51, 0\.502\)$|rgba\(17, 34, 51, 0\.50\d\)/);
    expect(tintedSurface("#ffffff", 0, "#1c212b")).toBe("#1c212b");
  });

  it("merges overlapping highlight spans", () => {
    const spans = findHighlightSpans("Hello world", [
      { text: "Hello" },
      { text: "lo wo" },
    ]);
    expect(spans).toEqual([{ start: 0, length: 8 }]);
  });

  it("hashes tags deterministically regardless of case or whitespace", () => {
    expect(getTagStyle("  ambient ")).toEqual(getTagStyle("AMBIENT"));
    expect(getTagStyle("ANIME").bg).not.toBe(getTagStyle("MOVIE").bg);
  });
});

describe("metrics utilities", () => {
  it("computes score fills, inks, and budgets", () => {
    expect(scoreFill(0)).toBe(tokens["semantic.color.surface.elevated"]);
    expect(scoreFill(7.5)).toBe(tokens["semantic.color.accent.orange"]);
    expect(scoreFill(8.2)).toBe(tokens["semantic.color.score.high"]);
    expect(scoreFill(9.4)).toBe(tokens["semantic.color.score.excellent"]);
    expect(scoreFill(10.0)).toBe(tokens["semantic.color.score.exceptional"]);

    expect(scoreInk(9.5)).toBe(tokens["semantic.color.score.excellent-ink"]);
    expect(formatScore(7.25)).toBe("7.3 / 10.0");
    expect(withinBudget(0.01, false)).toBe(true);
    expect(withinBudget(0.02, false)).toBe(false);
    expect(withinBudget(0.14, true)).toBe(true);
    expect(cssVar("semantic.color.accent.primary")).toBe("var(--semantic-color-accent-primary)");
  });
});

describe("theme store and diffing", () => {
  it("diffs, applies, and restores ThemeConfig cleanly", () => {
    const base = defaultThemeConfig();
    const modified = cloneThemeConfig(base);
    modified.colors.accent = "#ff5500";
    modified.base_font_px = 15;
    modified.table_row_height_px = 32;

    const changes = diffThemeConfigs(base, modified);
    expect(changes.map((c) => c.label)).toEqual(["Accent", "Base font size", "Table row height"]);

    themeStore.apply(modified);
    expect(themeColor("Accent")).toBe("#ff5500");
    expect(document.documentElement.style.getPropertyValue("--semantic-color-accent-primary")).toBe("#ff5500");
    expect(document.documentElement.style.getPropertyValue("--semantic-geometry-base-font-px")).toBe("15px");
    expect(currentScoreColor(8.5)).toBe(tokens["semantic.color.score.high"]);
    expect(currentTagStyle("CORE").bg).toMatch(/^#/);

    themeStore.apply(base);
    expect(themeColor("Accent")).toBe(tokens["semantic.color.accent.primary"]);
  });
});
