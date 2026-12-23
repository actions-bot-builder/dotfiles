<script lang="ts">
  import type { HTMLInputAttributes } from "svelte/elements";
  import { tokens } from "../tokens/tokens";
  import { mix } from "../utilities/color";
  import { px } from "../utilities/metrics";

  export type Validation = "none" | "valid" | "error";

  type Props = Omit<HTMLInputAttributes, "value"> & {
    value?: string;
    compact?: boolean;
    tightInset?: boolean;
    validation?: Validation;
    clearable?: boolean;
    clearOnEscape?: boolean;
    label?: string;
    inputEl?: HTMLInputElement | null;
    onclear?: () => void;
    onReturn?: () => void;
  };

  let {
    value = $bindable(""),
    compact = false,
    tightInset = false,
    validation = "none",
    clearable = false,
    clearOnEscape = true,
    label,
    disabled = false,
    placeholder = "",
    class: className = "",
    inputEl = $bindable(null),
    onclear,
    onReturn,
    onkeydown,
    ...rest
  }: Props = $props();

  let invalidFill = $derived(
    mix(
      tokens["semantic.color.surface.window"],
      tokens["semantic.color.accent.danger"],
      tokens["component.input.error-tint-amount"],
    ),
  );

  let radius = $derived(
    px(compact ? tokens["component.input.radius-compact"] : tokens["component.input.radius"]),
  );

  function handleKeyDown(event: KeyboardEvent & { currentTarget: HTMLInputElement }) {
    if (event.key === "Escape" && clearOnEscape && clearable && value !== "") {
      event.preventDefault();
      value = "";
      onclear?.();
      return;
    }
    if (event.key === "Enter") {
      onReturn?.();
    }
    onkeydown?.(event);
  }
</script>

<div
  class="cui-input {className}"
  data-cui-component="TextInput"
  data-compact={compact}
  data-tight={tightInset}
  data-validation={validation}
  data-disabled={disabled}
  style:--cui-input-radius={radius}
  style:--cui-input-invalid={invalidFill}
>
  <input
    {...rest}
    bind:this={inputEl}
    bind:value
    {disabled}
    {placeholder}
    aria-label={label}
    class="cui-input__field"
    aria-invalid={validation === "error" ? "true" : undefined}
    onkeydown={handleKeyDown}
  />
  {#if clearable && value !== "" && !disabled}
    <button
      type="button"
      class="cui-input__clear"
      aria-label="Clear"
      onclick={() => {
        value = "";
        onclear?.();
        inputEl?.focus();
      }}>×</button
    >
  {/if}
</div>

<style>
  .cui-input {
    position: relative;
    display: flex;
    align-items: center;
    width: 100%;
    min-width: 80px;
    height: 26px;
    border-radius: var(--cui-input-radius);
    background: var(--semantic-color-surface-input-idle);
    overflow: hidden;
  }

  .cui-input[data-compact="true"] {
    height: var(--component-button-height-compact);
  }

  .cui-input:hover:not([data-disabled="true"]):not(:focus-within) {
    background: var(--semantic-color-surface-input-hover);
  }

  .cui-input:focus-within:not([data-disabled="true"]) {
    background: var(--semantic-color-surface-input);
  }

  .cui-input[data-validation="error"] {
    background: var(--cui-input-invalid);
  }

  .cui-input[data-validation="valid"]:not(:focus-within) {
    background: var(--semantic-color-surface-input-idle);
  }

  .cui-input[data-disabled="true"] {
    background: var(--semantic-color-surface-elevated);
  }

  .cui-input::after {
    content: "";
    position: absolute;
    left: 2px;
    right: 2px;
    bottom: 0;
    height: var(--component-input-underline-thickness-rest);
    border-radius: var(--component-input-underline-radius);
    background: var(--semantic-color-border-default);
    pointer-events: none;
  }

  .cui-input:focus-within::after {
    height: var(--component-input-underline-thickness-focused);
    background: var(--semantic-color-accent-primary);
  }

  .cui-input[data-validation="error"]::after {
    background: var(--semantic-color-text-error);
  }

  .cui-input[data-disabled="true"]::after {
    display: none;
  }

  .cui-input__field {
    flex: 1 1 auto;
    min-width: 0;
    height: 100%;
    padding-inline: var(--component-input-padding-horizontal);
    border: 0;
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    outline: none;
  }

  .cui-input[data-compact="true"] .cui-input__field {
    padding-inline: var(--component-input-padding-horizontal-compact);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-input[data-tight="true"] .cui-input__field {
    padding-inline: var(--component-input-padding-horizontal-tight);
  }

  .cui-input__field::placeholder {
    color: var(--semantic-color-text-dim);
  }

  .cui-input[data-validation="valid"] .cui-input__field {
    color: var(--semantic-color-accent-success-hover);
  }

  .cui-input[data-disabled="true"] .cui-input__field {
    color: var(--semantic-color-text-dim);
  }

  .cui-input__clear {
    flex: 0 0 auto;
    width: 18px;
    height: 100%;
    margin-right: var(--primitive-spacing-4);
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-md);
    line-height: 1;
  }

  .cui-input__clear:hover {
    color: var(--semantic-color-text-primary);
  }

  .cui-input:has(.cui-input__clear) .cui-input__field {
    padding-right: calc(
      var(--component-input-padding-horizontal) + var(--primitive-spacing-16)
    );
  }
</style>
