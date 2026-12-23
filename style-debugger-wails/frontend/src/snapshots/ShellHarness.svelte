<script lang="ts">
  import App from "../App.svelte";

  // The shell has no C++ reference: the C++ gallery snapshots tab pages, while
  // this covers the Wails-only window chrome, menubar, toolbar, tab strip and
  // status bar as one image.
  let { width, height }: { width: number; height: number } = $props();
</script>

<div class="snapshot-canvas snapshot-shell" style:width="{width}px" style:height="{height}px">
  <App />
</div>
