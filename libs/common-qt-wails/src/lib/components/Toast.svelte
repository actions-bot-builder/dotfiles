<script lang="ts">
  import type { Snippet } from "svelte";
  import { tokens } from "../tokens/tokens";

  export type ToastSeverity = "info" | "success" | "warning" | "error";

  type Props = {
    heading: string;
    body?: string;
    severity?: ToastSeverity;
    dismissible?: boolean;
    timeout?: number;
    ondismiss?: () => void;
  };

  let {
    heading,
    body = "",
    severity = "info",
    dismissible = true,
    timeout,
    ondismiss,
  }: Props = $props();

  const accents: Record<ToastSeverity, string> = {
    info: tokens["semantic.color.accent.info"],
    success: tokens["semantic.color.accent.success"],
    warning: tokens["semantic.color.accent.warning"],
    error: tokens["semantic.color.accent.danger"],
  };

  const glyphs: Record<ToastSeverity, string> = {
    info: "",
    success: "✓",
    warning: "⚠",
    error: "✕",
  };

  // InAppToast::severityGlyph() and the toast token's own timer; a caller that
  // passes a timeout gets the same auto-dismiss the Qt stack uses.
  $effect(() => {
    if (!timeout) return;
    const handle = setTimeout(() => ondismiss?.(), timeout);
    return () => clearTimeout(handle);
  });
</script>

<!-- InAppToast::paintEvent(): the plain surface with the severity's own colour
     as a 4px stripe down the leading edge and the panel inset shade over the
     fill. Not a tinted card, and no stroke. -->
<div
  class="cui-toast"
  role={severity === "error" ? "alert" : "status"}
  data-severity={severity}
  style:--cui-toast-accent={accents[severity]}
>
  <span class="cui-toast__stripe" aria-hidden="true"></span>
  {#if glyphs[severity]}
    <span class="cui-toast__glyph" aria-hidden="true">{glyphs[severity]}</span>
  {/if}
  <div class="cui-toast__text">
    <strong class="cui-toast__heading">{heading}</strong>
    {#if body}
      <p class="cui-toast__body">{body}</p>
    {/if}
  </div>
  {#if dismissible}
    <button type="button" class="cui-toast__close" aria-label="Dismiss" onclick={() => ondismiss?.()}>
      ×
    </button>
  {/if}
</div>

<style>
  .cui-toast {
    position: relative;
    display: flex;
    align-items: flex-start;
    gap: var(--primitive-spacing-8);
    min-width: var(--component-popover-toast-min-width);
    max-width: var(--component-popover-toast-max-width);
    min-height: var(--component-popover-toast-min-height);
    padding: var(--component-popover-padding-y) var(--component-popover-padding-x);
    padding-left: calc(var(--component-popover-padding-x) + var(--component-popover-toast-accent-width));
    border-radius: var(--component-popover-toast-radius);
    background: var(--semantic-color-surface-default);
    box-shadow: inset 0 5px 5px -3px rgb(0 0 0 / 0.09);
    overflow: hidden;
  }

  .cui-toast__stripe {
    position: absolute;
    inset: 0 auto 0 0;
    width: var(--component-popover-toast-accent-width);
    background: var(--cui-toast-accent);
  }

  .cui-toast__glyph {
    color: var(--cui-toast-accent);
    font-size: var(--semantic-font-size-base);
    line-height: 1.4;
  }

  .cui-toast__text {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-2);
    min-width: 0;
  }

  .cui-toast__heading {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-semibold);
  }

  .cui-toast__body {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-sm);
  }

  .cui-toast__close {
    margin-left: auto;
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-lg);
    line-height: 1;
  }

  .cui-toast__close:hover {
    color: var(--semantic-color-text-primary);
  }
</style>
