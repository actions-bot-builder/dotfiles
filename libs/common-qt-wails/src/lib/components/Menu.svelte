<script lang="ts">
  import { DropdownMenu } from "bits-ui";

  export interface MenuEntry {
    label?: string;
    shortcut?: string;
    disabled?: boolean;
    separator?: boolean;
    onselect?: () => void;
  }

  type Props = {
    items: MenuEntry[];
    label?: string;
  };

  let { items, label = "Menu" }: Props = $props();
</script>

<DropdownMenu.Root>
  <DropdownMenu.Trigger class="cui-menu__trigger" aria-label={label}>···</DropdownMenu.Trigger>
  <DropdownMenu.Portal>
    <DropdownMenu.Content class="cui-menu" sideOffset={4} align="start">
      {#each items as item, index (`${index}-${item.label ?? "separator"}`)}
        {#if item.separator}
          <DropdownMenu.Separator class="cui-menu__separator" />
        {:else}
          <DropdownMenu.Item
            class="cui-menu__item"
            disabled={item.disabled ?? false}
            onSelect={item.onselect}
          >
            <span>{item.label}</span>
            {#if item.shortcut}
              <span class="cui-menu__shortcut">{item.shortcut}</span>
            {/if}
          </DropdownMenu.Item>
        {/if}
      {/each}
    </DropdownMenu.Content>
  </DropdownMenu.Portal>
</DropdownMenu.Root>

<style>
  :global(.cui-menu__trigger) {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 20px;
    height: 20px;
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-base);
    line-height: 1;
  }

  :global(.cui-menu__trigger:hover) {
    background: var(--semantic-color-surface-selection);
    color: var(--semantic-color-text-primary);
  }

  :global(.cui-menu) {
    z-index: 60;
    min-width: 180px;
    padding: var(--primitive-spacing-4);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-default);
    border-radius: var(--component-popover-radius);
    background: var(--semantic-color-surface-combo-popup-background);
    box-shadow: 0 8px 20px rgb(0 0 0 / 0.4);
  }

  :global(.cui-menu__item) {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-12);
    height: var(--semantic-geometry-control-height-px);
    padding-inline: var(--primitive-spacing-8);
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    outline: none;
    cursor: default;
  }

  :global(.cui-menu__item[data-highlighted]) {
    background: var(--semantic-color-surface-selection);
  }

  :global(.cui-menu__item[data-disabled]) {
    color: var(--semantic-color-text-dim);
  }

  :global(.cui-menu__shortcut) {
    margin-left: auto;
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-xs);
  }

  :global(.cui-menu__separator) {
    height: var(--semantic-geometry-border-width);
    margin: var(--primitive-spacing-4) 0;
    background: var(--semantic-color-border-subtle);
  }
</style>
