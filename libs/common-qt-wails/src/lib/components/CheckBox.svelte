<script lang="ts">
  import { Checkbox } from "bits-ui";
  import { Check } from "@lucide/svelte";
  import type { Snippet } from "svelte";

  type Props = {
    checked?: boolean;
    indeterminate?: boolean;
    disabled?: boolean;
    label?: string;
    labelFontSize?: string;
    onCheckedChange?: (checked: boolean) => void;
    children?: Snippet;
  };

  let {
    checked = $bindable(false),
    indeterminate = $bindable(false),
    disabled = false,
    label = "",
    labelFontSize = "var(--semantic-font-size-sm)",
    onCheckedChange,
    children,
  }: Props = $props();
</script>

<Checkbox.Root
  bind:checked
  bind:indeterminate
  {disabled}
  class="cui-checkbox"
  style="--cui-checkbox-label-size: {labelFontSize}"
  {onCheckedChange}
>
  <span
    class="cui-checkbox__box"
    data-checked={checked}
    data-indeterminate={indeterminate}
    aria-hidden="true"
  >
    {#if indeterminate}
      <!-- drawCheckMark()'s partial state: three dots across the middle, so
           "some of the children" is not read as "all of them". -->
      <span class="cui-checkbox__dots">
        <span></span><span></span><span></span>
      </span>
    {:else if checked}
      <Check class="cui-checkbox__tick" stroke-width={1.5} />
    {/if}
  </span>
  <span class="cui-checkbox__label">
    {#if children}
      {@render children()}
    {:else}
      {label}
    {/if}
  </span>
</Checkbox.Root>

<style>
  :global(.cui-checkbox) {
    display: flex;
    align-items: center;
    /* The label starts one border-width past the indicator, then its own
       spacing, the way CE_CheckBoxLabel measures it. */
    gap: calc(
      var(--component-choice-checkbox-label-spacing) + var(--semantic-geometry-border-width)
    );
    padding: 0;
    background: none;
    color: var(--semantic-color-text-primary);
    font: inherit;
    text-align: left;
  }

  :global(.cui-checkbox:disabled) {
    color: var(--semantic-color-text-dim);
  }

  .cui-checkbox__box {
    position: relative;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    width: var(--component-choice-checkbox-size);
    height: var(--component-choice-checkbox-size);
    border: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-default);
    border-radius: var(--component-choice-checkbox-radius);
    background: var(--semantic-color-surface-default);
  }

  :global(.cui-checkbox:hover) .cui-checkbox__box {
    border-color: var(--semantic-color-accent-primary);
  }

  :global(.cui-checkbox:disabled) .cui-checkbox__box {
    opacity: 0.55;
  }

  .cui-checkbox__box[data-checked="true"] {
    border-color: var(--semantic-color-accent-primary);
    background: var(--semantic-color-surface-selection);
  }

  :global(.cui-checkbox__tick) {
    width: 82%;
    height: 82%;
    color: var(--semantic-color-text-primary);
  }

  .cui-checkbox__dots {
    display: flex;
    align-items: center;
    justify-content: center;
    gap: 2px;
    width: 100%;
    height: 100%;
  }

  .cui-checkbox__dots span {
    width: 1.5px;
    height: 1.5px;
    border-radius: 50%;
    background: var(--semantic-color-text-primary);
  }

  /* CE_CheckBoxLabel: the text starts after the indicator and is painted one
     type step below the UI text. */
  .cui-checkbox__label {
    font-size: var(--cui-checkbox-label-size);
    line-height: var(--component-choice-checkbox-size);
  }
</style>
