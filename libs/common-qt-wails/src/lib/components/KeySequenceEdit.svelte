<script lang="ts">
  import TextInput from "./TextInput.svelte";

  type Props = {
    value?: string;
    class?: string;
  };

  let { value = $bindable("Ctrl+Shift+X"), class: className = "" }: Props = $props();

  function handleKeyDown(e: KeyboardEvent) {
    if (["Control", "Shift", "Alt", "Meta"].includes(e.key)) return;
    e.preventDefault();
    const parts: string[] = [];
    if (e.ctrlKey) parts.push("Ctrl");
    if (e.altKey) parts.push("Alt");
    if (e.shiftKey) parts.push("Shift");
    if (e.metaKey) parts.push("Meta");
    parts.push(e.key.length === 1 ? e.key.toUpperCase() : e.key);
    value = parts.join("+");
  }
</script>

<div class="cui-keyseq {className}" data-cui-component="KeySequenceEdit">
  <TextInput
    {value}
    readonly={true}
    placeholder="Press shortcut…"
    onkeydown={handleKeyDown}
  />
</div>

<style>
  .cui-keyseq {
    width: 100%;
  }
</style>
