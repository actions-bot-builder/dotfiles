<script lang="ts">
  import { Tabs } from "bits-ui";
  import { Plus, X } from "@lucide/svelte";
  import type { Snippet } from "svelte";

  export interface TabDefinition {
    value: string;
    label: string;
    icon?: Snippet;
  }

  type Props = {
    tabs: TabDefinition[];
    value?: string;
    documentMode?: boolean;
    paneBorderVisible?: boolean;
    closeButtonsVisible?: boolean;
    addTabButtonVisible?: boolean;
    onTabClose?: (value: string) => void;
    onAddTab?: () => void;
    panel?: Snippet<[string]>;
    onValueChange?: (value: string) => void;
  };

  let {
    tabs,
    value = $bindable(tabs[0]?.value ?? ""),
    documentMode = true,
    paneBorderVisible = true,
    closeButtonsVisible = false,
    addTabButtonVisible = false,
    onTabClose,
    onAddTab,
    panel,
    onValueChange,
  }: Props = $props();

  $effect(() => {
    if ((!value || !tabs.some((t) => t.value === value)) && tabs[0]) {
      value = tabs[0].value;
    }
  });

  function formatLabel(raw: string): string {
    return raw.length > 21 ? `${raw.slice(0, 21)}…` : raw;
  }
</script>

<Tabs.Root bind:value class="cui-tabs" {onValueChange}>
  <Tabs.List class="cui-tabs__list" data-document={documentMode} aria-label="Tab bar">
    {#each tabs as tab (tab.value)}
      <div class="cui-tabs__item" data-selected={tab.value === value ? "true" : "false"}>
        <Tabs.Trigger value={tab.value} class="cui-tabs__tab" title={tab.label}>
          {#if tab.icon}
            <span class="cui-tabs__icon">{@render tab.icon()}</span>
          {/if}
          <span>{formatLabel(tab.label)}</span>
        </Tabs.Trigger>
        {#if closeButtonsVisible}
          <button
            type="button"
            class="cui-tabs__close"
            title="Close this tab"
            aria-label="Close {tab.label}"
            onclick={(e) => {
              e.stopPropagation();
              onTabClose?.(tab.value);
            }}
          >
            <X size={13} />
          </button>
        {/if}
      </div>
    {/each}
    {#if addTabButtonVisible}
      <button
        type="button"
        class="cui-tabs__add"
        title="Open another tab"
        aria-label="Open another tab"
        onclick={() => onAddTab?.()}
      >
        <Plus size={11} />
      </button>
    {/if}
  </Tabs.List>
  {#each tabs as tab (tab.value)}
    <Tabs.Content
      value={tab.value}
      class="cui-tabs__panel"
      data-bordered={paneBorderVisible ? "true" : "false"}
    >
      {#if panel && value === tab.value}
        {@render panel(tab.value)}
      {/if}
    </Tabs.Content>
  {/each}
</Tabs.Root>

<style>
  :global(.cui-tabs) {
    display: flex;
    flex-direction: column;
    min-height: 0;
    height: 100%;
  }

  :global(.cui-tabs__list) {
    display: flex;
    align-items: flex-end;
    gap: var(--component-tabs-gap);
    flex: 0 0 auto;
    overflow-x: auto;
    scrollbar-width: none;
  }

  :global(.cui-tabs__list::-webkit-scrollbar) {
    display: none;
  }

  .cui-tabs__item {
    position: relative;
    display: inline-flex;
    align-items: center;
    height: 30px;
    border: var(--semantic-geometry-border-width) solid var(--component-tabs-pane-border);
    border-bottom: 0;
    border-radius: var(--component-tabs-pane-radius) var(--component-tabs-pane-radius) 0 0;
    background: var(--semantic-color-surface-default);
    flex-shrink: 0;
  }

  .cui-tabs__item:hover:not([data-selected="true"]) {
    background: var(--semantic-color-surface-selection);
  }

  .cui-tabs__item[data-selected="true"] {
    background: var(--semantic-color-surface-window);
    margin-bottom: -1px;
    padding-bottom: 1px;
    z-index: 1;
  }

  :global(.cui-tabs__tab) {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    height: 100%;
    padding: 0 var(--component-tabs-padding-right) 0 var(--component-tabs-padding-left);
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-sm);
    font-weight: var(--primitive-font-weight-semibold);
    line-height: 1;
    white-space: nowrap;
  }

  .cui-tabs__item:hover :global(.cui-tabs__tab) {
    color: var(--semantic-color-text-primary);
  }

  .cui-tabs__item[data-selected="true"] :global(.cui-tabs__tab) {
    color: var(--semantic-color-accent-primary);
  }

  .cui-tabs__icon {
    display: inline-flex;
    align-items: center;
  }

  .cui-tabs__close {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: var(--component-tabs-close-button-size);
    height: var(--component-tabs-close-button-size);
    margin-right: var(--component-tabs-close-button-margin);
    color: var(--semantic-color-text-dim);
    border-radius: var(--primitive-radius-xs);
  }

  .cui-tabs__close:hover {
    color: var(--semantic-color-text-primary);
  }

  .cui-tabs__add {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    align-self: center;
    width: var(--component-tabs-add-button-size);
    height: var(--component-tabs-add-button-size);
    margin-left: var(--component-tabs-add-button-gap);
    border-radius: var(--primitive-radius-sm);
    background: var(--semantic-color-surface-raised);
    color: var(--semantic-color-text-secondary);
    flex-shrink: 0;
  }

  .cui-tabs__add:hover {
    background: var(--semantic-color-surface-selection-inactive);
    color: var(--semantic-color-text-primary);
  }

  :global(.cui-tabs__panel) {
    flex: 1 1 auto;
    min-height: 0;
    background: var(--semantic-color-surface-window);
    border-radius: 0 var(--component-tabs-pane-radius) var(--component-tabs-pane-radius)
      var(--component-tabs-pane-radius);
    overflow: hidden;
  }

  :global(.cui-tabs__panel[data-bordered="true"]) {
    border: var(--semantic-geometry-border-width) solid var(--component-tabs-pane-border);
  }

  :global(.cui-tabs__panel[data-bordered="false"]) {
    border-top: var(--semantic-geometry-border-width) solid var(--component-tabs-pane-border);
  }

  :global(.cui-tabs__panel:focus-visible) {
    outline-offset: calc(-1 * var(--component-button-focus-ring-width));
  }
</style>
