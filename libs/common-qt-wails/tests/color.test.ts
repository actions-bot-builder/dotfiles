import { describe, expect, it } from "vitest";
import {
  contrastRatio,
  contrastTextColor,
  darker,
  lighter,
  mix,
  parseColor,
  pressedShade,
  relativeLuminance,
  toHex,
} from "../src/lib/utilities/color";
import { tokens } from "../src/lib/tokens/tokens";

function saturation(color: string): number {
  const { r, g, b } = parseColor(color);
  const max = Math.max(r, g, b);
  const min = Math.min(r, g, b);
  return max === 0 ? 0 : (max - min) / max;
}

describe("QColor::darker", () => {
  it("halves HSV value, not each channel", () => {
    expect(darker("#ff0000", 2)).toBe("#800000");
    expect(darker("#00ff00", 2)).toBe("#008000");
    expect(darker("#0000ff", 2)).toBe("#000080");
  });

  it("is the identity at factor 1", () => {
    expect(darker("#94b4ea", 1)).toBe("#94b4ea");
  });

  it("keeps a hue's saturation, which is why it is not CSS brightness()", () => {
    const source = "#94b4ea";
    const shaded = darker(source, 1.15);
    expect(saturation(shaded)).toBeCloseTo(saturation(source), 2);
    expect(shaded).not.toBe(source);
  });

  it("clamps at black instead of going negative", () => {
    expect(darker("#101010", 10)).toBe("#020202");
  });
});

describe("QColor::lighter", () => {
  it("lifts HSV value and clamps at white", () => {
    expect(lighter("#808080", 2)).toBe("#ffffff");
    expect(lighter("#000080", 2)).toBe("#0000ff");
  });
});

describe("StylePrivate::pressedShade", () => {
  // The Qt painter derives a held button's fill from its own resting fill, so a
  // green button presses onto a deeper green rather than a palette colour.
  it("is darker(fill, 1.15)", () => {
    const fill = tokens["semantic.color.accent.success"];
    expect(pressedShade(fill)).toBe(darker(fill, 1.15));
    expect(pressedShade(fill)).not.toBe(fill);
  });
});

describe("mix", () => {
  it("interpolates per channel and rounds", () => {
    expect(mix("#000000", "#ffffff", 0.5)).toBe("#808080");
    expect(mix("#000000", "#ffffff", 0)).toBe("#000000");
    expect(mix("#000000", "#ffffff", 1)).toBe("#ffffff");
  });
});

describe("parse and serialise", () => {
  it("round-trips an alpha colour", () => {
    const parsed = parseColor("#254a5e8c");
    expect(parsed).toEqual({ r: 0x25, g: 0x4a, b: 0x5e, a: 140 / 255 });
    expect(toHex(parsed)).toBe("#254a5e8c");
  });

  it("reads the CSS rgba() shape the token generator emits", () => {
    expect(parseColor("rgba(37, 74, 94, 0.549)")).toEqual({
      r: 37,
      g: 74,
      b: 94,
      a: 0.549,
    });
  });

  it("rejects a colour it cannot parse", () => {
    expect(() => parseColor("colour")).toThrow(/unsupported colour/);
  });
});

describe("WCAG helpers", () => {
  it("reads the extremes", () => {
    expect(relativeLuminance("#000000")).toBe(0);
    expect(relativeLuminance("#ffffff")).toBeCloseTo(1, 5);
    expect(contrastRatio("#000000", "#ffffff")).toBeCloseTo(21, 5);
  });

  // contrastTextColor() picks one of the theme's two inks, not black or white,
  // and the chosen ink must clear AA for body text.
  it("picks the theme ink that stays readable on the fill", () => {
    for (const fill of [
      tokens["semantic.color.accent.primary"],
      tokens["semantic.color.accent.success"],
      tokens["semantic.color.accent.warning"],
      tokens["semantic.color.surface.button"],
    ]) {
      const ink = contrastTextColor(fill);
      expect([tokens["semantic.color.text.primary"], tokens["semantic.color.text.on-accent"]]).toContain(ink);
      expect(contrastRatio(fill, ink)).toBeGreaterThanOrEqual(4.5);
    }
  });
});
