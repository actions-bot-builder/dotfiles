<script lang="ts">
  import TagBadge from "./TagBadge.svelte";
  import SmallButton from "./SmallButton.svelte";
  import TextInput from "./TextInput.svelte";
  import TagPopupBox from "./TagPopupBox.svelte";

  type Props = {
    tags?: string[];
    suggestions?: string[];
    allowCustomTags?: boolean;
    editable?: boolean;
    onTagsChanged?: (tags: string[]) => void;
    class?: string;
  };

  let {
    tags = $bindable([]),
    suggestions = [],
    allowCustomTags = false,
    editable = true,
    onTagsChanged,
    class: className = "",
  }: Props = $props();

  let inlineDraft = $state("");
  let popupOpen = $state(false);
  let history = $state<string[][]>([[...tags]]);
  let historyIdx = $state(0);

  function pushTags(next: string[]) {
    tags = next;
    const trimmed = history.slice(0, historyIdx + 1);
    trimmed.push([...next]);
    if (trimmed.length > 100) trimmed.shift();
    history = trimmed;
    historyIdx = trimmed.length - 1;
    onTagsChanged?.(next);
  }

  function insertTag(raw: string): boolean {
    const clean = raw.replace(/^#+/, "").trim();
    if (!clean) return false;
    if (tags.some((t) => t.toLowerCase() === clean.toLowerCase())) return false;
    pushTags([...tags, clean]);
    return true;
  }

  function removeTag(tag: string) {
    pushTags(tags.filter((t) => t.toLowerCase() !== tag.toLowerCase()));
  }

  function commitInline() {
    const parts = inlineDraft.split(",").map((p) => p.replace(/^#+/, "").trim()).filter(Boolean);
    if (parts.length === 0) return;
    const next = [...tags];
    let changed = false;
    for (const part of parts) {
      if (!next.some((t) => t.toLowerCase() === part.toLowerCase())) {
        next.push(part);
        changed = true;
      }
    }
    inlineDraft = "";
    if (changed) pushTags(next);
  }

  function handleKeyDown(e: KeyboardEvent) {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "z" && inlineDraft === "") {
      e.preventDefault();
      if (e.shiftKey) {
        if (historyIdx < history.length - 1) {
          historyIdx += 1;
          tags = [...(history[historyIdx] ?? [])];
          onTagsChanged?.(tags);
        }
      } else if (historyIdx > 0) {
        historyIdx -= 1;
        tags = [...(history[historyIdx] ?? [])];
        onTagsChanged?.(tags);
      }
    }
  }
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div class="cui-chip-editor {className}" data-cui-component="TagChipEditor" onkeydown={handleKeyDown}>
  <div class="cui-chip-flow">
    {#each tags as tag (tag)}
      <TagBadge {tag} removable={editable} onRemove={removeTag} />
    {/each}
    {#if editable && allowCustomTags}
      <div class="cui-chip-input-box">
        <TextInput
          bind:value={inlineDraft}
          compact={true}
          placeholder="Add tag…"
          oninput={() => {
            if (inlineDraft.includes(",")) commitInline();
          }}
          onReturn={commitInline}
        />
      </div>
    {/if}
    {#if editable && suggestions.length > 0}
      <div class="cui-chip-add-wrap">
        <SmallButton variant="dashedAdd" onclick={() => (popupOpen = !popupOpen)}>
          + Tag
        </SmallButton>
        {#if popupOpen}
          <div class="cui-chip-popup-pos">
            <TagPopupBox
              availableTags={suggestions}
              selectedTags={tags}
              onTagsChanged={(next) => {
                pushTags(next);
              }}
              onClose={() => (popupOpen = false)}
            />
          </div>
        {/if}
      </div>
    {/if}
  </div>
</div>

<style>
  .cui-chip-editor {
    position: relative;
    width: 100%;
  }

  .cui-chip-flow {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px;
  }

  .cui-chip-input-box {
    width: 115px;
  }

  .cui-chip-add-wrap {
    position: relative;
  }

  .cui-chip-popup-pos {
    position: absolute;
    top: calc(100% + 4px);
    left: 0;
    z-index: 250;
  }
</style>
