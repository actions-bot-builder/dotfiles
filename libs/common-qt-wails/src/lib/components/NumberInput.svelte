<script lang="ts">
  import { ChevronDown, ChevronUp } from "@lucide/svelte";

  type Props = {
    value?: number;
    min?: number;
    max?: number;
    step?: number;
    decimals?: number;
    prefix?: string;
    suffix?: string;
    disabled?: boolean;
    compact?: boolean;
    label?: string;
    onchange?: (value: number) => void;
  };

  let {
    value = $bindable(0),
    min = 0,
    max = 1000,
    step = 1,
    decimals = 0,
    prefix = "",
    suffix = "",
    disabled = false,
    compact = false,
    label = "Number",
    onchange,
  }: Props = $props();

  let draft = $state("");

  let display = $derived(
    `${prefix}${value.toFixed(decimals)}${suffix}`,
  );

  function set(next: number) {
    value = Math.min(max, Math.max(min, Number(next.toFixed(decimals))));
    draft = "";
    onchange?.(value);
  }

  function commit(raw: string) {
    const parsed = Number(raw.replace(/[^0-9.,-]/g, "").replace(",", "."));
    if (Number.isFinite(parsed)) {
      set(parsed);
    } else {
      draft = "";
    }
  }
</script>

<div class="cui-spin" data-compact={compact} data-disabled={disabled}>
  <input
    class="cui-spin__field"
    aria-label={label}
    {disabled}
    value={draft === "" ? display : draft}
    oninput={(event) => (draft = event.currentTarget.value)}
    onblur={(event) => commit(event.currentTarget.value)}
    onkeydown={(event) => {
      if (event.key === "Enter") {
        commit(event.currentTarget.value);
        event.currentTarget.blur();
      } else if (event.key === "ArrowUp") {
        event.preventDefault();
        set(value + step);
      } else if (event.key === "ArrowDown") {
        event.preventDefault();
        set(value - step);
      }
    }}
  />
  <div class="cui-spin__arrows">
    <button
      type="button"
      class="cui-spin__arrow"
      aria-label="Increment"
      {disabled}
      onclick={() => set(value + step)}
    >
      <ChevronUp stroke-width={1.6} />
    </button>
    <button
      type="button"
      class="cui-spin__arrow"
      aria-label="Decrement"
      {disabled}
      onclick={() => set(value - step)}
    >
      <ChevronDown stroke-width={1.6} />
    </button>
  </div>
</div>

<style>
  .cui-spin {
    position: relative;
    display: flex;
    align-items: stretch;
    min-width: 80px;
    height: 26px;
    border-radius: var(--component-input-radius);
    background: var(--semantic-color-surface-input-idle);
    overflow: hidden;
  }

  .cui-spin[data-compact="true"] {
    height: var(--component-button-height-compact);
  }

  .cui-spin:focus-within {
    background: var(--semantic-color-surface-input);
  }

  .cui-spin::after {
    content: "";
    position: absolute;
    left: 2px;
    right: 2px;
    bottom: 0;
    height: var(--component-input-underline-thickness-rest);
    border-radius: var(--component-input-underline-radius);
    background: var(--semantic-color-border-default);
  }

  .cui-spin:focus-within::after {
    height: var(--component-input-underline-thickness-focused);
    background: var(--semantic-color-accent-primary);
  }

  .cui-spin__field {
    flex: 1 1 auto;
    min-width: 0;
    padding-inline: var(--component-input-padding-horizontal)
      var(--component-input-spinbox-padding);
    border: 0;
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    outline: none;
  }

  .cui-spin[data-disabled="true"] .cui-spin__field {
    color: var(--semantic-color-text-dim);
  }

  /* QSpinBox's two arrows in one 16px column. */
  .cui-spin__arrows {
    display: flex;
    flex-direction: column;
    width: var(--component-input-spinbox-arrow-width);
  }

  .cui-spin__arrow {
    display: flex;
    flex: 1 1 50%;
    align-items: center;
    justify-content: center;
    color: var(--semantic-color-text-accent);
    min-height: 0;
  }

  .cui-spin__arrow :global(svg) {
    width: 10px;
    height: 100%;
  }

  .cui-spin[data-disabled="true"] .cui-spin__arrow {
    color: var(--semantic-color-text-dim);
  }
</style>
