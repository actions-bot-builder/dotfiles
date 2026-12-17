<script lang="ts">
  import MasterDetailView from "../src/lib/components/MasterDetailView.svelte";
  import type { StandardListItem } from "../src/lib/components/StandardListView.svelte";

  type Props = {
    items: StandardListItem[];
  };

  let { items }: Props = $props();
</script>

<MasterDetailView {items} showStatus>
  {#snippet detail(item)}
    <span>Detail: {item?.title ?? "none"}</span>
  {/snippet}
</MasterDetailView>
