// Score bands and geometry a stylesheet cannot compute. Values come from the
// generated TypeScript token module, never from literals here.

import { tokens } from "../tokens/tokens";
import { contrastTextColor } from "./color";

export interface ScoreBand {
  threshold: number;
  fill: string;
}

export function px(value: number): string {
  return `${value}px`;
}

// The Qt gallery's score colours, highest threshold first.
export function scoreFill(
  score: number,
  customStops?: Record<string, string>,
  elevatedHex: string = tokens["semantic.color.surface.elevated"],
): string {
  if (score <= 0) {
    return elevatedHex;
  }
  if (customStops && Object.keys(customStops).length > 0) {
    const stops = Object.entries(customStops)
      .map(([k, v]) => [Number(k), v] as const)
      .filter(([k]) => Number.isFinite(k))
      .sort((a, b) => a[0] - b[0]);
    if (stops.length > 0) {
      let chosen = stops[0]![1];
      for (const [threshold, color] of stops) {
        if (score >= threshold) {
          chosen = color;
        } else {
          break;
        }
      }
      return chosen;
    }
  }
  if (score < tokens["component.badge.score-threshold-mid"]) {
    return tokens["semantic.color.accent.danger"];
  }
  if (score < tokens["component.badge.score-threshold-high"]) {
    return tokens["semantic.color.accent.orange"];
  }
  if (score < tokens["component.badge.score-threshold-excellent"]) {
    return tokens["semantic.color.score.high"];
  }
  if (score < tokens["component.badge.score-threshold-exceptional"]) {
    return tokens["semantic.color.score.excellent"];
  }
  return tokens["semantic.color.score.exceptional"];
}

export function scoreInk(
  score: number,
  customStops?: Record<string, string>,
  excellentInk: string = tokens["semantic.color.score.excellent-ink"],
  textPrimary: string = tokens["semantic.color.text.primary"],
  textOnAccent: string = tokens["semantic.color.text.on-accent"],
  elevatedHex: string = tokens["semantic.color.surface.elevated"],
): string {
  if (score >= tokens["component.badge.score-threshold-excellent"]) {
    return excellentInk;
  }
  return contrastTextColor(
    scoreFill(score, customStops, elevatedHex),
    textPrimary,
    textOnAccent,
  );
}

export function formatScore(score: number): string {
  return `${score.toFixed(1)} / 10.0`;
}

export const rowHeight = {
  compact: tokens["component.list.row-height-compact"],
  medium: tokens["component.list.row-height-medium"],
  default: tokens["component.list.row-height-default"],
  thumbnail: tokens["component.list.row-height-thumbnail"],
} as const;

export const tableGeometry = {
  headerHeight: tokens["component.table.header-height"],
  minSectionSize: tokens["component.table.min-section-size"],
  cellInset: tokens["component.table.cell-inset-horizontal"],
} as const;

export const TEXT_HEAVY_CEILING = 0.15;
export const SHAPE_CEILING = 0.01;

export function withinBudget(diff: number, textHeavy: boolean): boolean {
  return diff <= (textHeavy ? TEXT_HEAVY_CEILING : SHAPE_CEILING);
}
