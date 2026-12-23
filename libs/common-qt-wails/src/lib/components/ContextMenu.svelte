<script lang="ts">
  import { ContextMenu as BitsContextMenu } from "bits-ui";
  import { Check } from "@lucide/svelte";
  import type { Snippet } from "svelte";
  import type { MenuEntry } from "./Menu.svelte";

  export interface ContextMenuItem extends MenuEntry {
    checkable?: boolean;
    checked?: boolean;
  }

  type Props = {
    items: ContextMenuItem[];
    children?: Snippet;
  };

  let { items, children }: Props = $props();
</script>

<BitsContextMenu.Root>
  <BitsContextMenu.Trigger class="cui-context-trigger">
    {@render children?.()}
  </BitsContextMenu.Trigger>
  <BitsContextMenu.Portal>
    <BitsContextMenu.Content class="cui-menu">
      {#each items as item, idx (`${idx}-${item.label ?? "sep"}`)}
        {#if item.separator}
          <BitsContextMenu.Separator class="cui-menu__separator" />
        {:else}
          <BitsContextMenu.Item
            class="cui-menu__item"
            disabled={item.disabled ?? false}
            onSelect={(e) => {
              if (item.checkable) {
                e.preventDefault();
                item.checked = !item.checked;
              }
              item.onselect?.();
            }}
          >
            <span class="cui-ctx-check">
              {#if item.checkable && item.checked}
                <Check size={12} />
              {/if}
            </span>
            <span>{item.label}</span>
            {#if item.shortcut}
              <span class="cui-menu__shortcut">{item.shortcut}</span>
            {/if}
          </BitsContextMenu.Item>
        {/if}
      {/each}
    </BitsContextMenu.Content>
  </BitsContextMenu.Portal>
</BitsContextMenu.Root>

<style>
  :global(.cui-context-trigger) {
    display: block;
    width: 100%;
  }

  .cui-ctx-check {
    display: inline-flex;
    width: 14px;
    color: var(--semantic-color-accent-success-hover);
  }
</style>
