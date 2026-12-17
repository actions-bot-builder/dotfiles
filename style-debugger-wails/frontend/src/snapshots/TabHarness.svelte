<script lang="ts">
  import StandardWidgetsPage from "../gallery/pages/StandardWidgetsPage.svelte";
  import ViewsDelegatesPage from "../gallery/pages/ViewsDelegatesPage.svelte";
  import ComponentsPage from "../gallery/pages/ComponentsPage.svelte";
  import DialogsToastsPage from "../gallery/pages/DialogsToastsPage.svelte";
  import RatingsMetersPage from "../gallery/pages/RatingsMetersPage.svelte";
  import ThemeContrastPage from "../gallery/pages/ThemeContrastPage.svelte";
  import EditorSyntaxPage from "../gallery/pages/EditorSyntaxPage.svelte";
  import ComponentMatrixPage from "../gallery/pages/ComponentMatrixPage.svelte";

  // The C++ gallery photographs each tab page alone at 1200x1000, so this page
  // mounts the page component directly instead of the gallery shell. Component
  // Matrix has no C++ reference; it is captured as a Wails-owned baseline.
  let { tab, width, height }: { tab: string; width: number; height: number } = $props();
</script>

<div
  class="snapshot-canvas snapshot-tab"
  data-tab={tab}
  style:width="{width}px"
  style:height="{height}px"
>
  {#if tab === "standard"}
    <StandardWidgetsPage />
  {:else if tab === "views"}
    <ViewsDelegatesPage />
  {:else if tab === "components"}
    <ComponentsPage />
  {:else if tab === "dialogs"}
    <DialogsToastsPage />
  {:else if tab === "ratings"}
    <RatingsMetersPage />
  {:else if tab === "theme"}
    <ThemeContrastPage />
  {:else if tab === "editor"}
    <EditorSyntaxPage />
  {:else if tab === "matrix"}
    <ComponentMatrixPage />
  {:else}
    <span class="snapshot-unknown">unknown tab {tab}</span>
  {/if}
</div>
