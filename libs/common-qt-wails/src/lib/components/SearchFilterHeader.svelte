<script lang="ts">
  import SearchBar from "./SearchBar.svelte";
  import CheckBox from "./CheckBox.svelte";

  export interface FilterOption {
    id: string;
    label: string;
    checked: boolean;
    tooltip?: string;
  }

  type Props = {
    query?: string;
    placeholder?: string;
    options?: FilterOption[];
    statusText?: string;
    onFilterChanged?: (query: string) => void;
    onOptionChanged?: (id: string, checked: boolean) => void;
    class?: string;
  };

  let {
    query = $bindable(""),
    placeholder = "Filter records…",
    options = $bindable([]),
    statusText = "",
    onFilterChanged,
    onOptionChanged,
    class: className = "",
  }: Props = $props();
</script>

<div class="cui-search-header {className}" data-cui-component="SearchFilterHeader">
  <SearchBar bind:value={query} {placeholder} {onFilterChanged} />
  <div class="cui-search-header-row">
    {#each options as opt (opt.id)}
      <div title={opt.tooltip}>
        <CheckBox
          checked={opt.checked}
          label={opt.label}
          onCheckedChange={(checked) => {
            options = options.map((entry) =>
              entry.id === opt.id ? { ...entry, checked } : entry,
            );
            onOptionChanged?.(opt.id, checked);
          }}
        />
      </div>
    {/each}
    {#if statusText}
      <span class="cui-caption">{statusText}</span>
    {/if}
    <span class="cui-spacer"></span>
  </div>
</div>

<style>
  .cui-search-header {
    display: flex;
    flex-direction: column;
    gap: 6px;
    width: 100%;
  }

  .cui-search-header-row {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 12px;
  }

  .cui-spacer {
    flex: 1;
  }
</style>
