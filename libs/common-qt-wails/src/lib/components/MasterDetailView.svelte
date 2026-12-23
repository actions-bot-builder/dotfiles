<script lang="ts">
  import type { Snippet } from "svelte";
  import SearchBar from "./SearchBar.svelte";
  import StandardListView, { type StandardListItem } from "./StandardListView.svelte";
  import SplitPane from "./SplitPane.svelte";

  type Props = {
    items: StandardListItem[];
    query?: string;
    selectedId?: string;
    searchPlaceholder?: string;
    debounceMs?: number;
    defaultSize?: number;
    showStatus?: boolean;
    /** Fall back to the first row when nothing is selected (Qt leaves it empty). */
    autoSelectFirst?: boolean;
    statusFormat?: (matched: number, total: number) => string;
    searchExtra?: Snippet;
    detail?: Snippet<[StandardListItem | undefined]>;
    onSelect?: (item: StandardListItem) => void;
    class?: string;
  };

  let {
    items,
    query = $bindable(""),
    selectedId = $bindable(""),
    searchPlaceholder = "Search…",
    debounceMs = 120,
    defaultSize = 44,
    showStatus = false,
    autoSelectFirst = true,
    statusFormat = (m, t) => `Showing ${m} of ${t}`,
    searchExtra,
    detail,
    onSelect,
    class: className = "",
  }: Props = $props();

  const filtered = $derived.by(() => {
    const tokens = query.trim().toLowerCase().split(/\s+/).filter(Boolean);
    if (tokens.length === 0) return items;
    return items.filter((item) => {
      const hay = `${item.title} ${item.subtitle ?? ""}`.toLowerCase();
      return tokens.every((tok) => hay.includes(tok));
    });
  });

  const selectedItem = $derived(
    filtered.find((i) => i.id === selectedId) ?? (autoSelectFirst ? filtered[0] : undefined),
  );
</script>

<div class="cui-master-detail {className}" data-cui-component="MasterDetailView">
  <div class="cui-md-search-row">
    <SearchBar bind:value={query} placeholder={searchPlaceholder} {debounceMs} />
    {#if searchExtra}
      {@render searchExtra()}
    {/if}
  </div>

  <div class="cui-md-body">
    <SplitPane direction="horizontal" {defaultSize}>
      {#snippet first()}
        <div class="cui-md-list-pane">
          <div class="cui-md-list-wrap">
            <StandardListView
              items={filtered}
              bind:activeId={selectedId}
              onSelect={(item) => onSelect?.(item)}
            />
          </div>
          {#if showStatus}
            <div class="cui-muted cui-md-status">
              {statusFormat(filtered.length, items.length)}
            </div>
          {/if}
        </div>
      {/snippet}
      {#snippet second()}
        <div class="cui-md-detail-pane">
          {#if detail}
            {@render detail(selectedItem)}
          {/if}
        </div>
      {/snippet}
    </SplitPane>
  </div>
</div>

<style>
  .cui-master-detail {
    display: flex;
    flex-direction: column;
    gap: 8px;
    width: 100%;
    height: 100%;
    min-height: 0;
  }

  .cui-md-search-row {
    display: flex;
    align-items: center;
    gap: 8px;
  }

  .cui-md-body {
    flex: 1;
    min-height: 0;
  }

  .cui-md-list-pane {
    display: flex;
    flex-direction: column;
    gap: 4px;
    height: 100%;
    min-height: 0;
  }

  .cui-md-list-wrap {
    flex: 1;
    min-height: 0;
  }

  .cui-md-status {
    font-size: var(--semantic-font-size-xs);
    text-align: right;
  }

  .cui-md-detail-pane {
    height: 100%;
    min-height: 0;
    display: flex;
    flex-direction: column;
  }
</style>
