<script lang="ts">
  import { tokens } from "../tokens/tokens";
  import { contrastTextColor } from "../utilities/color";

  export type BadgeVariant = "neutral" | "success" | "warning" | "danger";

  type Props = {
    text?: string;
    variant?: BadgeVariant;
    compact?: boolean;
  };

  let { text = "", variant = "neutral", compact = false }: Props = $props();

  const fills: Record<BadgeVariant, string> = {
    neutral: tokens["semantic.color.surface.raised"],
    success: tokens["semantic.color.accent.success"],
    warning: tokens["semantic.color.accent.warning"],
    danger: tokens["semantic.color.accent.danger"],
  };

  let fill = $derived(fills[variant]);
  let ink = $derived(
    variant === "neutral"
      ? tokens["semantic.color.text.primary"]
      : contrastTextColor(fill),
  );
</script>

<span
  class="cui-badge"
  data-variant={variant}
  data-compact={compact}
  style:--cui-badge-fill={fill}
  style:--cui-badge-ink={ink}
>
  {text}
</span>

<style>
  .cui-badge {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    min-width: 34px;
    height: 22px;
    padding-inline: var(--primitive-spacing-8);
    border-radius: var(--component-badge-radius);
    background: var(--cui-badge-fill);
    color: var(--cui-badge-ink);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-semibold);
    letter-spacing: 0.5px;
    text-transform: uppercase;
    white-space: nowrap;
  }

  .cui-badge[data-compact="true"] {
    height: 18px;
    padding-inline: var(--primitive-spacing-6);
  }
</style>
