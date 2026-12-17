<script lang="ts">
  import { RadioGroup } from "bits-ui";

  export interface RadioOption {
    value: string;
    label: string;
    disabled?: boolean;
  }

  type Props = {
    value?: string;
    options: RadioOption[];
    disabled?: boolean;
    label?: string;
    onValueChange?: (value: string) => void;
  };

  let {
    value = $bindable(""),
    options,
    disabled = false,
    label = "Options",
    onValueChange,
  }: Props = $props();
</script>

<RadioGroup.Root
  bind:value
  {disabled}
  class="cui-radio-group"
  aria-label={label}
  {onValueChange}
>
  {#each options as option (option.value)}
    <RadioGroup.Item
      value={option.value}
      disabled={option.disabled ?? false}
      class="cui-radio"
    >
      <!-- The dot follows the group's value rather than a Bits data attribute:
           one source of truth, and the indicator cannot disagree with the
           stored selection while an animation is in flight. -->
      <span class="cui-radio__disc" data-checked={value === option.value} aria-hidden="true">
        <span class="cui-radio__dot"></span>
      </span>
      <span class="cui-radio__label">{option.label}</span>
    </RadioGroup.Item>
  {/each}
</RadioGroup.Root>

<style>
  :global(.cui-radio-group) {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    align-items: flex-start;
  }

  :global(.cui-radio) {
    display: flex;
    align-items: center;
    gap: calc(
      var(--component-choice-radio-label-spacing) + var(--semantic-geometry-border-width)
    );
    padding: 0;
    background: none;
    color: var(--semantic-color-text-primary);
    font: inherit;
    font-size: var(--semantic-font-size-sm);
    text-align: left;
  }

  :global(.cui-radio:disabled) {
    color: var(--semantic-color-text-dim);
  }

  .cui-radio__disc {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    width: var(--component-choice-radio-size);
    height: var(--component-choice-radio-size);
    border: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-default);
    border-radius: 50%;
    background: var(--semantic-color-surface-default);
  }

  :global(.cui-radio:hover) .cui-radio__disc {
    border-color: var(--semantic-color-accent-primary);
  }

  :global(.cui-radio:disabled) .cui-radio__disc {
    opacity: 0.55;
  }

  .cui-radio__disc[data-checked="true"] {
    border-color: var(--semantic-color-accent-primary);
    background: var(--semantic-color-surface-selection);
  }

  /* PE_IndicatorRadioButton: a 42% disc, centred, in the primary ink. */
  .cui-radio__dot {
    width: 42%;
    height: 42%;
    border-radius: 50%;
    background: transparent;
  }

  .cui-radio__disc[data-checked="true"] .cui-radio__dot {
    background: var(--semantic-color-text-primary);
  }

  .cui-radio__label {
    line-height: var(--component-choice-radio-size);
  }
</style>
