<script lang="ts">
  import type { Snippet } from "svelte";
  import Dialog from "./Dialog.svelte";
  import TabBar, { type TabDefinition } from "./TabBar.svelte";
  import Button from "./Button.svelte";

  type Props = {
    open?: boolean;
    title: string;
    tabs: TabDefinition[];
    activeTab?: string;
    saveLabel?: string;
    cancelLabel?: string;
    onSave?: () => boolean | Promise<boolean>;
    tabContent?: Snippet<[string]>;
    footerExtra?: Snippet;
  };

  let {
    open = $bindable(false),
    title,
    tabs,
    activeTab = $bindable(tabs[0]?.value ?? ""),
    saveLabel = "Save",
    cancelLabel = "Cancel",
    onSave,
    tabContent,
    footerExtra,
  }: Props = $props();

  async function handleSave() {
    if (onSave) {
      const ok = await onSave();
      if (!ok) return;
    }
    open = false;
  }
</script>

<Dialog bind:open {title}>
  <div class="cui-settings-tabs">
    <TabBar {tabs} bind:value={activeTab}>
      {#snippet panel(id)}
        <div class="cui-settings-tab-body">
          {@render tabContent?.(id)}
        </div>
      {/snippet}
    </TabBar>
  </div>
  {#snippet footer()}
    {#if footerExtra}
      <div class="cui-settings-footer-extra">
        {@render footerExtra()}
      </div>
    {/if}
    {#if cancelLabel}
      <Button onclick={() => (open = false)}>{cancelLabel}</Button>
    {/if}
    <Button variant="success" onclick={handleSave}>{saveLabel}</Button>
  {/snippet}
</Dialog>

<style>
  .cui-settings-tabs {
    min-height: 180px;
  }

  .cui-settings-tab-body {
    padding: 10px;
    display: flex;
    flex-direction: column;
    gap: 8px;
  }

  .cui-settings-footer-extra {
    margin-right: auto;
  }
</style>
