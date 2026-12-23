<script lang="ts">
  import SelectionPopupBox from "./SelectionPopupBox.svelte";

  type Props = {
    availableTags: string[];
    selectedTags?: string[];
    singleSelection?: boolean;
    title?: string;
    showAllOption?: boolean;
    onTagsChanged?: (selected: string[]) => void;
    onClose?: () => void;
    class?: string;
  };

  let {
    availableTags,
    selectedTags = $bindable([]),
    singleSelection = false,
    title = "Select Tags:",
    showAllOption = false,
    onTagsChanged,
    onClose,
    class: className = "",
  }: Props = $props();

  const normalizedAvailable = $derived(
    Array.from(
      new Set(
        availableTags
          .map((t) => t.trim().toUpperCase())
          .filter((t) => t.length > 0),
      ),
    ),
  );
</script>

<SelectionPopupBox
  items={normalizedAvailable}
  bind:selected={selectedTags}
  {singleSelection}
  {title}
  searchPlaceholder="Filter tags"
  showClearOption={showAllOption}
  clearOptionLabel="All Tags"
  useTagColors={true}
  onSelectionChanged={onTagsChanged}
  {onClose}
  class={className}
/>
