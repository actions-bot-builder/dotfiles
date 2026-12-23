<script lang="ts">
  import { Select } from "bits-ui";
  import { ChevronDown } from "@lucide/svelte";

  export interface ComboOption {
    value: string;
    label: string;
  }

  type Props = {
    options: (ComboOption | string)[];
    value?: string;
    placeholder?: string;
    disabled?: boolean;
    inline?: boolean;
    compact?: boolean;
    editable?: boolean;
    label?: string;
    onValueChange?: (value: string) => void;
  };

  let {
    options,
    value = $bindable(""),
    placeholder = "Select an option",
    disabled = false,
    inline = false,
    compact = false,
    editable = false,
    label = "Selection",
    onValueChange,
  }: Props = $props();

  let normalizedOptions = $derived<ComboOption[]>(
    options.map((opt) => (typeof opt === "string" ? { value: opt, label: opt } : opt)),
  );

  let selectedLabel = $derived(
    normalizedOptions.find((option) => option.value === value)?.label ?? value ?? "",
  );
</script>

<div class="cui-combo" data-inline={inline} data-compact={compact}>
  {#if editable}
    <div class="cui-combo__editable">
      <input
        type="text"
        class="cui-combo__input"
        aria-label={label}
        {disabled}
        {placeholder}
        bind:value
        oninput={() => onValueChange?.(value)}
      />
      <Select.Root
        type="single"
        bind:value
        items={normalizedOptions}
        {disabled}
        {onValueChange}
      >
        <Select.Trigger class="cui-combo__drop-btn" aria-label="Open {label} options">
          <ChevronDown class="cui-combo__chevron" stroke-width={1.6} />
        </Select.Trigger>
        <Select.Portal>
          <Select.Content class="cui-combo__content" sideOffset={2}>
            <Select.Viewport class="cui-combo__viewport">
              {#each normalizedOptions as option (option.value)}
                <Select.Item
                  value={option.value}
                  label={option.label}
                  class="cui-combo__item"
                  data-selected={option.value === value}
                >
                  {option.label}
                </Select.Item>
              {/each}
            </Select.Viewport>
          </Select.Content>
        </Select.Portal>
      </Select.Root>
    </div>
  {:else}
    <Select.Root
      type="single"
      bind:value
      items={normalizedOptions}
      {disabled}
      {onValueChange}
    >
      <Select.Trigger class="cui-combo__field" aria-label={label}>
        <span class="cui-combo__value" data-placeholder={selectedLabel === ""}>
          {selectedLabel || placeholder}
        </span>
        <ChevronDown class="cui-combo__chevron" stroke-width={1.6} />
      </Select.Trigger>
      <Select.Portal>
        <Select.Content class="cui-combo__content" sideOffset={2}>
          <Select.Viewport class="cui-combo__viewport">
            {#each normalizedOptions as option (option.value)}
              <Select.Item
                value={option.value}
                label={option.label}
                class="cui-combo__item"
                data-selected={option.value === value}
              >
                {option.label}
              </Select.Item>
            {/each}
          </Select.Viewport>
        </Select.Content>
      </Select.Portal>
    </Select.Root>
  {/if}
</div>

<style>
  .cui-combo {
    display: inline-block;
    width: 100%;
    min-width: 110px;
  }

  /* In a table cell the wrapper sets the row height; without this the field's
     height: 100% resolves against an auto-height parent and collapses to the
     text height. */
  .cui-combo[data-inline="true"] {
    height: 100%;
    /* The cell owns the width; the default 110px minimum would overflow it. */
    min-width: 0;
  }

  .cui-combo__editable {
    position: relative;
    display: flex;
    align-items: center;
    width: 100%;
    height: 26px;
    border-radius: var(--component-input-radius);
    background: var(--semantic-color-surface-combo-popup);
  }

  .cui-combo[data-compact="true"] .cui-combo__editable {
    height: var(--component-button-height-compact);
  }

  .cui-combo__editable::after {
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

  .cui-combo__editable:focus-within::after {
    height: var(--component-input-underline-thickness-focused);
    background: var(--semantic-color-accent-primary);
  }

  .cui-combo__input {
    flex: 1 1 auto;
    min-width: 0;
    height: 100%;
    border: 0;
    outline: none;
    background: transparent;
    padding-left: var(--component-input-padding-horizontal);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
  }

  :global(.cui-combo__drop-btn) {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 24px;
    height: 100%;
    background: transparent;
    border: 0;
    cursor: pointer;
  }

  :global(.cui-combo__field) {
    position: relative;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--primitive-spacing-8);
    width: 100%;
    height: 26px;
    padding: 0 var(--component-input-padding-horizontal);
    border-radius: var(--component-input-radius);
    background: var(--semantic-color-surface-combo-popup);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    text-align: left;
  }

  :global(.cui-combo[data-compact="true"]) :global(.cui-combo__field) {
    height: var(--component-button-height-compact);
    border-radius: var(--component-input-radius-compact);
    font-size: var(--semantic-font-size-xs);
  }

  /* The C++ table delegate fills the whole cell with the combo popup surface
     (#29364d), rounds its corners and paints no underline. The screenshot
     probes in views-delegates.png confirm that fill and radius. */
  :global(.cui-combo[data-inline="true"]) :global(.cui-combo__field) {
    height: 100%;
    padding-inline: var(--component-input-padding-horizontal-tight);
    border-radius: var(--component-input-radius-compact);
    background: var(--semantic-color-surface-combo-popup);
    /* The delegate's editor is a full-size combo box, not a compact one. */
    font-size: var(--semantic-font-size-base);
  }

  :global(.cui-combo[data-inline="true"]) :global(.cui-combo__field)::after {
    display: none;
  }

  /* CC_ComboBox paints its arrow in the accent text colour, at the width the
     style's arrow strip leaves for it. */
  :global(.cui-combo[data-inline="true"]) :global(.cui-combo__chevron) {
    width: 14px;
    height: 14px;
    color: var(--semantic-color-text-accent);
  }

  :global(.cui-combo__field:disabled) {
    color: var(--semantic-color-text-dim);
    background: var(--semantic-color-surface-elevated);
  }

  :global(.cui-combo__field)::after {
    content: "";
    position: absolute;
    left: 2px;
    right: 2px;
    bottom: 0;
    height: var(--component-input-underline-thickness-rest);
    border-radius: var(--component-input-underline-radius);
    background: var(--semantic-color-border-default);
  }

  :global(.cui-combo__field[data-state="open"])::after,
  :global(.cui-combo__field:focus-visible)::after {
    height: var(--component-input-underline-thickness-focused);
    background: var(--semantic-color-accent-primary);
  }

  :global(.cui-combo__value) {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  :global(.cui-combo__value[data-placeholder="true"]) {
    color: var(--semantic-color-text-dim);
  }

  :global(.cui-combo__chevron) {
    flex: 0 0 auto;
    width: 10px;
    height: 10px;
    color: var(--semantic-color-text-accent);
  }

  :global(.cui-combo__field:disabled) :global(.cui-combo__chevron) {
    color: var(--semantic-color-text-dim);
  }

  :global(.cui-combo__content) {
    z-index: 440;
    min-width: var(--bits-select-anchor-width, 160px);
    padding: calc(var(--semantic-geometry-border-width) + var(--primitive-spacing-2));
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-default);
    border-radius: var(--component-popover-radius);
    background: var(--semantic-color-surface-combo-popup-background);
    box-shadow: 0 8px 20px rgba(0, 0, 0, 0.45);
  }

  :global(.cui-combo__viewport) {
    max-height: 260px;
    overflow-y: auto;
  }

  :global(.cui-combo__item) {
    display: flex;
    align-items: center;
    height: calc(var(--semantic-geometry-control-height-px) + var(--primitive-spacing-2));
    padding-inline: var(--primitive-spacing-8);
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    outline: none;
    cursor: pointer;
  }

  :global(.cui-combo__item[data-highlighted]) {
    background: var(--semantic-color-surface-row-hover);
  }

  :global(.cui-combo__item[data-selected="true"]) {
    background: var(--semantic-color-surface-selection);
  }
</style>
