<script lang="ts">
  import TextInput from "./TextInput.svelte";
  import Button from "./Button.svelte";

  type Props = {
    path?: string;
    placeholder?: string;
    browseTitle?: string;
    onBrowse?: (currentPath: string) => Promise<string | null | undefined>;
    onPathChanged?: (path: string) => void;
    class?: string;
  };

  let {
    path = $bindable(""),
    placeholder = "/absolute/path",
    browseTitle = "Select Folder",
    onBrowse,
    onPathChanged,
    class: className = "",
  }: Props = $props();

  async function handleBrowse() {
    if (!onBrowse) return;
    const chosen = await onBrowse(path);
    if (chosen) {
      path = chosen;
      onPathChanged?.(chosen);
    }
  }
</script>

<div class="cui-path-row {className}" data-cui-component="PathInputRow">
  <TextInput
    bind:value={path}
    {placeholder}
    oninput={() => onPathChanged?.(path.trim())}
  />
  <Button title={browseTitle} onclick={handleBrowse}>Browse...</Button>
</div>

<style>
  .cui-path-row {
    display: flex;
    align-items: center;
    gap: 6px;
    width: 100%;
  }

  /* The field's own 100% width would claim the row and clip the Browse label. */
  .cui-path-row > :global(.cui-input) {
    flex: 1 1 0;
    min-width: 0;
  }
</style>
