// Colour maths ported from the Qt style, so a web control presses, lightens and
// inks the way its QWidget counterpart does. These are not CSS filters:
// `brightness()` is a linear multiply on every channel, while QColor::darker()
// divides HSV *value*, which leaves saturated hues recognisably the same colour.

import { tokens } from "../tokens/tokens";

export interface Rgba {
  r: number;
  g: number;
  b: number;
  a: number;
}

export interface TagStyle {
  bg: string;
  border: string;
  text: string;
}

export interface HighlightSpan {
  start: number;
  length: number;
}

export interface HighlightTerm {
  text: string;
  caseSensitive?: boolean;
}

const HEX_PATTERN = /^#([0-9a-f]{3,8})$/i;
const RGBA_PATTERN = /^rgba?\(([^)]+)\)$/i;

function channel(digits: string): number {
  return Number.parseInt(digits, 16);
}

export function parseColor(input: string): Rgba {
  const value = input.trim();

  const hex = HEX_PATTERN.exec(value);
  if (hex) {
    const digits = hex[1] ?? "";
    if (digits.length === 3 || digits.length === 4) {
      const parts = digits.split("");
      const alpha = parts[3];
      return {
        r: channel((parts[0] ?? "0") + (parts[0] ?? "0")),
        g: channel((parts[1] ?? "0") + (parts[1] ?? "0")),
        b: channel((parts[2] ?? "0") + (parts[2] ?? "0")),
        a: alpha ? channel(alpha + alpha) / 255 : 1,
      };
    }
    if (digits.length === 6 || digits.length === 8) {
      return {
        r: channel(digits.slice(0, 2)),
        g: channel(digits.slice(2, 4)),
        b: channel(digits.slice(4, 6)),
        a: digits.length === 8 ? channel(digits.slice(6, 8)) / 255 : 1,
      };
    }
  }

  const functional = RGBA_PATTERN.exec(value);
  if (functional) {
    const parts = (functional[1] ?? "").split(/[\s,/]+/).filter(Boolean);
    const [r, g, b, a] = parts;
    if (r !== undefined && g !== undefined && b !== undefined) {
      return {
        r: Number(r),
        g: Number(g),
        b: Number(b),
        a: a === undefined ? 1 : Number(a),
      };
    }
  }

  throw new Error(`unsupported colour: ${input}`);
}

function tryParseColor(input: string): Rgba | null {
  try {
    return parseColor(input);
  } catch {
    return null;
  }
}

export function parseHexColor(text: string): string | null {
  const trimmed = text.trim();
  if (!trimmed || trimmed.length > 60) {
    return null;
  }
  const direct = HEX_PATTERN.exec(trimmed);
  if (direct?.[1] && [3, 4, 6, 8].includes(direct[1].length)) {
    const parsed = tryParseColor(trimmed);
    return parsed ? toHexString(parsed) : null;
  }
  const hexPrefix = /^0x([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/i.exec(trimmed);
  if (hexPrefix?.[1]) {
    const parsed = tryParseColor("#" + hexPrefix[1]);
    return parsed ? toHexString(parsed) : null;
  }
  if (!trimmed.includes("\n")) {
    const embedded = /#([0-9a-fA-F]{8}|[0-9a-fA-F]{6}|[0-9a-fA-F]{3,4})\b/.exec(trimmed);
    if (embedded?.[1]) {
      const parsed = tryParseColor("#" + embedded[1]);
      return parsed ? toHexString(parsed) : null;
    }
  }
  return null;
}

function clampByte(value: number): number {
  return Math.min(255, Math.max(0, Math.round(value)));
}

export function toHex({ r, g, b, a }: Rgba): string {
  const pair = (value: number) => clampByte(value).toString(16).padStart(2, "0");
  const base = `#${pair(r)}${pair(g)}${pair(b)}`;
  if (a >= 1) {
    return base;
  }
  return `${base}${pair(a * 255)}`;
}

export function toHexString(color: Rgba | string): string {
  const parsed = typeof color === "string" ? tryParseColor(color) : color;
  if (!parsed) {
    return "";
  }
  const pair = (value: number) => clampByte(value).toString(16).padStart(2, "0").toUpperCase();
  const base = `#${pair(parsed.r)}${pair(parsed.g)}${pair(parsed.b)}`;
  if (parsed.a >= 1) {
    return base;
  }
  return `${base}${pair(parsed.a * 255)}`;
}

export function toCssRgba(color: Rgba | string, alphaByteOverride?: number): string {
  const parsed = typeof color === "string" ? tryParseColor(color) : color;
  if (!parsed) {
    return "transparent";
  }
  const alphaByte = alphaByteOverride !== undefined ? clampByte(alphaByteOverride) : clampByte(parsed.a * 255);
  if (alphaByte === 255) {
    return toHex({ ...parsed, a: 1 });
  }
  return `rgba(${clampByte(parsed.r)}, ${clampByte(parsed.g)}, ${clampByte(parsed.b)}, ${Number(
    (alphaByte / 255).toFixed(3),
  )})`;
}

export interface Hsv {
  h: number;
  s: number;
  v: number;
}

export function rgbToHsv(r: number, g: number, b: number): Hsv {
  const red = r / 255;
  const green = g / 255;
  const blue = b / 255;
  const max = Math.max(red, green, blue);
  const min = Math.min(red, green, blue);
  const delta = max - min;

  let h = 0;
  if (delta !== 0) {
    if (max === red) {
      h = ((green - blue) / delta) % 6;
    } else if (max === green) {
      h = (blue - red) / delta + 2;
    } else {
      h = (red - green) / delta + 4;
    }
    h *= 60;
    if (h < 0) {
      h += 360;
    }
  }

  return { h, s: max === 0 ? 0 : delta / max, v: max };
}

export function hsvToRgb(h: number, s: number, v: number): Rgba {
  const hue = ((h % 360) + 360) % 360;
  const c = v * s;
  const x = c * (1 - Math.abs(((h / 60) % 2) - 1));
  const m = v - c;

  let red = 0;
  let green = 0;
  let blue = 0;
  if (hue < 60) {
    [red, green, blue] = [c, x, 0];
  } else if (hue < 120) {
    [red, green, blue] = [x, c, 0];
  } else if (hue < 180) {
    [red, green, blue] = [0, c, x];
  } else if (hue < 240) {
    [red, green, blue] = [0, x, c];
  } else if (hue < 300) {
    [red, green, blue] = [x, 0, c];
  } else {
    [red, green, blue] = [c, 0, x];
  }

  return { r: (red + m) * 255, g: (green + m) * 255, b: (blue + m) * 255, a: 1 };
}

// QColor::darker(factor): HSV value / factor, hue and saturation untouched.
export function darker(color: string, factor: number): string {
  const parsed = parseColor(color);
  const { h, s, v } = rgbToHsv(parsed.r, parsed.g, parsed.b);
  const shaded = hsvToRgb(h, s, Math.min(1, Math.max(0, v / factor)));
  return toHex({ ...shaded, a: parsed.a });
}

// QColor::lighter(factor): HSV value * factor.
export function lighter(color: string, factor: number): string {
  const parsed = parseColor(color);
  const { h, s, v } = rgbToHsv(parsed.r, parsed.g, parsed.b);
  const lifted = hsvToRgb(h, s, Math.min(1, Math.max(0, v * factor)));
  return toHex({ ...lifted, a: parsed.a });
}

// StylePrivate::mixColor(): per-channel linear interpolation, rounded.
export function mix(from: string, to: string, amount: number): string {
  const start = parseColor(from);
  const end = parseColor(to);
  const t = Math.min(1, Math.max(0, amount));
  return toHex({
    r: start.r + t * (end.r - start.r),
    g: start.g + t * (end.g - start.g),
    b: start.b + t * (end.b - start.b),
    a: start.a + t * (end.a - start.a),
  });
}

export function tintedSurface(
  tint: string,
  amount: number,
  windowBackground: string = tokens["semantic.color.surface.window"],
): string {
  return mix(windowBackground, tint, amount);
}

const UNPAINTED = new Set(["", "none", "transparent", "currentcolor", "inherit", "initial", "unset"]);

// StylePrivate::pressedShade(): the fill a held button shows.
export function pressedShade(fill: string): string {
  if (UNPAINTED.has(fill.trim().toLowerCase())) return fill;
  return darker(fill, 1.15);
}

function linearChannel(srgb: number): number {
  return srgb <= 0.03928 ? srgb / 12.92 : ((srgb + 0.055) / 1.055) ** 2.4;
}

export function relativeLuminance(color: string): number {
  const { r, g, b } = parseColor(color);
  return (
    0.2126 * linearChannel(r / 255) +
    0.7152 * linearChannel(g / 255) +
    0.0722 * linearChannel(b / 255)
  );
}

export function contrastRatio(a: string, b: string): number {
  const first = relativeLuminance(a);
  const second = relativeLuminance(b);
  const high = Math.max(first, second);
  const low = Math.min(first, second);
  return (high + 0.05) / (low + 0.05);
}

const defaultTextPrimary: string = tokens["semantic.color.text.primary"];
const defaultTextOnAccent: string = tokens["semantic.color.text.on-accent"];

// contrastTextColor(): the theme's two inks, not black and white. The accent
// ink wins ties, which is what the Qt helper does.
export function contrastTextColor(
  background: string,
  textPrimary: string = defaultTextPrimary,
  textOnAccent: string = defaultTextOnAccent,
): string {
  if (!tryParseColor(background)) {
    return textPrimary;
  }
  const backgroundLuminance = relativeLuminance(background);
  const ratio = (text: string) => {
    const textLuminance = relativeLuminance(text);
    const high = Math.max(backgroundLuminance, textLuminance);
    const low = Math.min(backgroundLuminance, textLuminance);
    return (high + 0.05) / (low + 0.05);
  };
  return ratio(textOnAccent) >= ratio(textPrimary) ? textOnAccent : textPrimary;
}

function hueDistance(lhs: number, rhs: number): number {
  const delta = Math.abs(lhs - rhs) % 360;
  return delta > 180 ? 360 - delta : delta;
}

function hueOfHex(hex: string): number {
  const parsed = tryParseColor(hex);
  if (!parsed) return 0;
  return rgbToHsv(parsed.r, parsed.g, parsed.b).h;
}

/**
 * Exact 64-bit FNV-1a + SplitMix64 port of CommonUi::getTagStyle(tag) in theme_store.cpp.
 */
export function getTagStyle(tag: string, colors: Record<string, string> = {}): TagStyle {
  const c = (name: string, fallback: string): string => colors[name] || fallback;
  const windowBg: string = c("window", tokens["semantic.color.surface.window"]);
  const green: string = c("success", tokens["semantic.color.accent.success"]);
  const accent: string = c("accent", tokens["semantic.color.accent.primary"]);
  const gold: string = c("warning", tokens["semantic.color.accent.warning"]);
  const violet: string = c("violet", tokens["semantic.color.accent.violet"]);
  const teal: string = c("teal", tokens["semantic.color.accent.teal"]);
  const rose: string = c("rose", tokens["semantic.color.accent.rose"]);
  const cyan: string = c("cyan", tokens["semantic.color.accent.info"]);
  const orange: string = c("orange", tokens["semantic.color.accent.orange"]);

  const accents = [
    { fill: green, border: green, text: c("success-hover", tokens["semantic.color.accent.success-hover"]), tint: 0.32, hue: hueOfHex(green) },
    { fill: accent, border: accent, text: c("accent-text", tokens["semantic.color.text.accent"]), tint: 0.35, hue: hueOfHex(accent) },
    { fill: gold, border: c("warning-border", tokens["semantic.color.border.warning"]), text: gold, tint: 0.30, hue: hueOfHex(gold) },
    { fill: violet, border: violet, text: lighter(violet, 1.12), tint: 0.35, hue: hueOfHex(violet) },
    { fill: teal, border: teal, text: cyan, tint: 0.32, hue: hueOfHex(teal) },
    { fill: rose, border: rose, text: lighter(rose, 1.12), tint: 0.32, hue: hueOfHex(rose) },
    { fill: cyan, border: cyan, text: lighter(cyan, 1.08), tint: 0.32, hue: hueOfHex(cyan) },
    { fill: orange, border: orange, text: lighter(orange, 1.08), tint: 0.30, hue: hueOfHex(orange) },
  ];

  const keyBytes = new TextEncoder().encode(tag.trim().toUpperCase());
  const mask64 = 0xffffffffffffffffn;
  let hash = 14695981039346656037n;
  for (const byte of keyBytes) {
    hash = ((hash ^ BigInt(byte)) * 1099511628211n) & mask64;
  }
  hash = (hash + 0x9e3779b97f4a7c15n) & mask64;
  hash = ((hash ^ (hash >> 30n)) * 0xbf58476d1ce4e5b9n) & mask64;
  hash = ((hash ^ (hash >> 27n)) * 0x94d049bb133111ebn) & mask64;
  hash = (hash ^ (hash >> 31n)) & mask64;

  const kTagHueCount = 8n;
  const kTagTints = 2n;
  const slot = hash % (kTagHueCount * kTagTints);
  const slotHue = Number(slot % kTagHueCount) * (360 / Number(kTagHueCount));
  const lighterShade = slot >= kTagHueCount;

  let nearest = accents[0]!;
  for (const item of accents) {
    if (hueDistance(slotHue, item.hue) < hueDistance(slotHue, nearest.hue)) {
      nearest = item;
    }
  }

  const parsedNearest = tryParseColor(nearest.fill) ?? { r: 148, g: 180, b: 234, a: 1 };
  const hsv = rgbToHsv(parsedNearest.r, parsedNearest.g, parsedNearest.b);
  const satByte = Math.round(hsv.s * 255) / 255;
  const valByte = Math.round(hsv.v * 255) / 255;
  const slotRgb = hsvToRgb(slotHue, satByte, valByte);
  const slotHex = toHex(slotRgb);
  const tint = nearest.tint + (lighterShade ? 0.16 : 0);
  const ink = lighterShade ? lighter(nearest.text, 1.15) : nearest.text;

  return {
    bg: tintedSurface(slotHex, tint, windowBg),
    border: nearest.border,
    text: ink,
  };
}

export function findHighlightSpans(text: string, terms: HighlightTerm[]): HighlightSpan[] {
  if (!text || terms.length === 0) {
    return [];
  }
  const raw: HighlightSpan[] = [];
  for (const term of terms) {
    const needle = term.text.trim();
    if (!needle) continue;
    const haystack = term.caseSensitive ? text : text.toLowerCase();
    const target = term.caseSensitive ? needle : needle.toLowerCase();
    let pos = 0;
    while (true) {
      const idx = haystack.indexOf(target, pos);
      if (idx === -1) break;
      raw.push({ start: idx, length: target.length });
      pos = idx + 1;
    }
  }
  if (raw.length === 0) {
    return [];
  }
  raw.sort((a, b) => (a.start !== b.start ? a.start - b.start : b.length - a.length));
  const merged: HighlightSpan[] = [];
  for (const span of raw) {
    if (merged.length === 0) {
      merged.push({ ...span });
      continue;
    }
    const last = merged[merged.length - 1]!;
    const lastEnd = last.start + last.length;
    const spanEnd = span.start + span.length;
    if (span.start <= lastEnd) {
      if (spanEnd > lastEnd) {
        last.length = spanEnd - last.start;
      }
    } else {
      merged.push({ ...span });
    }
  }
  return merged;
}
