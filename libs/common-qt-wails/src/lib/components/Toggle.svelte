<script lang="ts">
  import { Toggle } from "bits-ui";

  type Props = {
    pressed?: boolean;
    disabled?: boolean;
    label?: string;
    compact?: boolean;
    onPressedChange?: (pressed: boolean) => void;
  };

  let {
    pressed = $bindable(false),
    disabled = false,
    label = "",
    compact = false,
    onPressedChange,
  }: Props = $props();
</script>

<Toggle.Root
  bind:pressed
  {disabled}
  class="cui-toggle"
  data-compact={compact}
  aria-label={label || undefined}
  {onPressedChange}
>
  <span class="cui-toggle__track" aria-hidden="true">
    <span class="cui-toggle__thumb"></span>
  </span>
  {#if label}
    <span class="cui-toggle__label">{label}</span>
  {/if}
</Toggle.Root>

<style>
  :global(.cui-toggle) {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    padding: 0;
    background: none;
    color: var(--semantic-color-text-primary);
    font: inherit;
    text-align: left;
  }

  :global(.cui-toggle:disabled) {
    color: var(--semantic-color-text-dim);
  }

  .cui-toggle__track {
    position: relative;
    display: inline-block;
    flex: 0 0 auto;
    width: 32px;
    height: 18px;
    border: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-default);
    border-radius: 9px;
    background: var(--semantic-color-surface-input-idle);
    transition: background-color var(--primitive-motion-duration-hover)
      var(--primitive-motion-easing-out-cubic);
  }

  :global(.cui-toggle[aria-pressed="true"]) .cui-toggle__track {
    border-color: var(--semantic-color-accent-primary);
    background: var(--semantic-color-surface-selection);
  }

  :global(.cui-toggle:disabled) .cui-toggle__track {
    opacity: 0.55;
  }

  .cui-toggle__thumb {
    position: absolute;
    top: 50%;
    left: 2px;
    width: 12px;
    height: 12px;
    margin-top: -6px;
    border-radius: 50%;
    background: var(--semantic-color-text-secondary);
    transition: transform var(--primitive-motion-duration-hover)
      var(--primitive-motion-easing-out-cubic);
  }

  :global(.cui-toggle[aria-pressed="true"]) .cui-toggle__thumb {
    transform: translateX(14px);
    background: var(--semantic-color-accent-primary);
  }

  :global(.cui-toggle[data-compact="true"]) .cui-toggle__track {
    width: 28px;
    height: 16px;
  }

  :global(.cui-toggle[data-compact="true"]) .cui-toggle__thumb {
    width: 10px;
    height: 10px;
    margin-top: -5px;
  }

  :global(.cui-toggle[data-compact="true"][aria-pressed="true"]) .cui-toggle__thumb {
    transform: translateX(12px);
  }

  .cui-toggle__label {
    font-size: var(--semantic-font-size-sm);
  }
</style>
