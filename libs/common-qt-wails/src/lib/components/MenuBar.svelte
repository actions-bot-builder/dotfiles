<script module lang="ts">
  import type { MenuEntry } from "./Menu.svelte";

  export interface MenuBarMenu {
    id: string;
    label: string;
    items: MenuEntry[];
  }
</script>

<script lang="ts">
  import { DropdownMenu } from "bits-ui";

  type Props = {
    menus: MenuBarMenu[];
    class?: string;
  };

  let { menus, class: className = "" }: Props = $props();
  let openMenuId = $state<string | null>(null);

  function moveMenu(delta: number) {
    if (menus.length <= 1 || !openMenuId) return;
    const idx = menus.findIndex((m) => m.id === openMenuId);
    if (idx < 0) return;
    const next = menus[(idx + delta + menus.length) % menus.length];
    if (next) openMenuId = next.id;
  }

  // Once a menu is open focus lives in its portalled content, so the nav-level
  // listener never sees these keys; the content has to forward them.
  function handleKeydown(e: KeyboardEvent) {
    if (e.key !== "ArrowRight" && e.key !== "ArrowLeft") return;
    if (!openMenuId) return;
    e.preventDefault();
    moveMenu(e.key === "ArrowRight" ? 1 : -1);
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<nav
  class="cui-menubar {className}"
  data-cui-component="MenuBar"
  aria-label="Menu bar"
  onkeydown={handleKeydown}
>
  {#each menus as menu (menu.id)}
    <DropdownMenu.Root
      open={openMenuId === menu.id}
      onOpenChange={(next) => {
        if (next) {
          openMenuId = menu.id;
        } else if (openMenuId === menu.id) {
          openMenuId = null;
        }
      }}
    >
      <DropdownMenu.Trigger
        class="cui-menubar__item"
        data-open={openMenuId === menu.id ? "true" : "false"}
        onmouseenter={() => {
          if (openMenuId !== null && openMenuId !== menu.id) {
            openMenuId = menu.id;
          }
        }}
      >
        {menu.label}
      </DropdownMenu.Trigger>
      <DropdownMenu.Portal>
        <DropdownMenu.Content
          class="cui-menu"
          sideOffset={2}
          align="start"
          onkeydown={handleKeydown}
        >
          {#each menu.items as item, idx (`${idx}-${item.label ?? "sep"}`)}
            {#if item.separator}
              <DropdownMenu.Separator class="cui-menu__separator" />
            {:else}
              <DropdownMenu.Item
                class="cui-menu__item"
                disabled={item.disabled ?? false}
                onSelect={() => {
                  openMenuId = null;
                  item.onselect?.();
                }}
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
  {/each}
</nav>

<style>
  .cui-menubar {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    padding: 2px var(--primitive-spacing-6);
    background: var(--semantic-color-surface-window);
  }

  :global(.cui-menubar__item) {
    padding: 3px var(--primitive-spacing-8);
    border-radius: var(--primitive-radius-sm);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    line-height: 1.2;
    cursor: default;
  }

  :global(.cui-menubar__item:hover) {
    background: var(--semantic-color-surface-row-hover);
  }

  :global(.cui-menubar__item[data-open="true"]) {
    background: var(--semantic-color-surface-selection);
  }

  :global(.cui-menu) {
    z-index: 120;
    min-width: 190px;
    padding: var(--primitive-spacing-4);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-artwork);
    border-radius: var(--primitive-radius-sm);
    background: var(--semantic-color-surface-default);
    box-shadow:
      inset 0 2px 5px rgba(0, 0, 0, 0.2),
      inset 0 -3px 8px rgba(0, 0, 0, 0.25),
      0 8px 20px rgb(0 0 0 / 0.45);
  }

  :global(.cui-menu__item) {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-12);
    height: var(--semantic-geometry-control-height-px);
    padding-inline: var(--primitive-spacing-8);
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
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
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    font-style: italic;
  }

  :global(.cui-menu__separator) {
    height: var(--semantic-geometry-border-width);
    margin: var(--primitive-spacing-4) 3px;
    background: var(--semantic-color-border-default);
  }
</style>
