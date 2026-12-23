<script lang="ts">
  import { onDestroy } from "svelte";
  import { bridge } from "../../platform/bridge";
  import {
    Button,
    GroupBox,
    InsetPanel,
    MasterDetailView,
    PathInputRow,
    ResizableTextEdit,
    SearchBar,
    SmallButton,
    SplitPane,
    StandardListView,
    TagChipEditor,
    TextInput,
    type StandardListItem,
  } from "commonui-svelte";


  type Props = {
    onStatus?: (message: string, isError?: boolean) => void;
  };

  let { onStatus }: Props = $props();

  const recordItems: StandardListItem[] = Array.from({ length: 24 }, (_, idx) => ({
    id: `rec-${idx + 1}`,
    title: `Document Record #${idx + 1}`,
    height: 19,
    userData: `Details for record #${idx + 1}.\n\nThis record is ready for review.`,
  }));

  let selectedRecord = $state("");
  let suggestedTags = $state(["Favorites", "Watch later", "Animation"]);
  let customTags = $state(["Recently added", "Award winner"]);
  let notesText = $state("~/Videos/Example Show\n~/Videos/Example Movie\n~/Downloads/Media");
  let pathValue = $state("/srv/library");

  let autoSaveText = $state("");
  let autoSaveStatus = $state("Ready");
  let autoSaveTimer: ReturnType<typeof setTimeout> | null = null;

  let statusDisplay = $state("Ready");
  let statusKind = $state<"neutral" | "success" | "warning" | "error">("neutral");

  let searchFilter = $state("");
  const searchRecords: StandardListItem[] = [
    "The Last Garden",
    "Summer Roads",
    "Quiet City",
    "Blue Horizon",
    "The Long Weekend",
  ].map((title, idx) => ({
    id: `slc-${idx}`,
    title,
    height: 32,
  }));

  const filteredSearchRecords = $derived.by(() => {
    const q = searchFilter.trim().toLowerCase();
    if (!q) return searchRecords;
    return searchRecords.filter((item) => item.title.toLowerCase().includes(q));
  });

  function stageAutoSave(value: string) {
    autoSaveText = value;
    autoSaveStatus = "Saving…";
    if (autoSaveTimer) clearTimeout(autoSaveTimer);
    autoSaveTimer = setTimeout(() => {
      autoSaveStatus = "Saved";
      onStatus?.("Note saved");
    }, 1500);
  }

  // A pending save must not keep this page (and its listeners) alive after the
  // user switches tabs; the flush is only meaningful while the page is mounted.
  onDestroy(() => {
    if (autoSaveTimer) {
      clearTimeout(autoSaveTimer);
      autoSaveTimer = null;
    }
  });

  function flushAutoSave() {
    if (autoSaveTimer) {
      clearTimeout(autoSaveTimer);
      autoSaveTimer = null;
    }
    autoSaveStatus = "Saved";
    onStatus?.("Note saved");
  }
</script>

<div class="components-tab">
  <SplitPane defaultSize={46} minSize={24}>
    {#snippet first()}
      <div class="components-tab__left">
        <MasterDetailView
          items={recordItems}
          bind:selectedId={selectedRecord}
          autoSelectFirst={false}
          searchPlaceholder="Search records…"
        >
          {#snippet detail(item)}
            <div class="components-tab__detail">
              <div class="components-tab__detail-title">
                {item?.title ?? "Select a record"}
              </div>
              <textarea
                readonly
                aria-label="Record detail"
                class="components-tab__detail-body cui-selectable"
                value={String(item?.userData ?? "")}
              ></textarea>
            </div>
          {/snippet}
        </MasterDetailView>
      </div>
    {/snippet}
    {#snippet second()}
      <div class="cui-scroll components-tab__right">
        <GroupBox title="Suggested tags">
          <TagChipEditor
            bind:tags={suggestedTags}
            suggestions={["Favorites", "Watch later", "Animation", "Drama", "Classic", "Family"]}
            onTagsChanged={() => onStatus?.("Tags updated")}
          />
        </GroupBox>

        <GroupBox title="Custom tags">
          <TagChipEditor
            bind:tags={customTags}
            allowCustomTags
            onTagsChanged={() => onStatus?.("Tags updated")}
          />
        </GroupBox>

        <GroupBox title="Read-only tags">
          <TagChipEditor
            tags={["Classics", "Award winners", "Staff picks"]}
            editable={false}
          />
        </GroupBox>

        <GroupBox title="Notes">
          <ResizableTextEdit
            title="Notes"
            hint="Drag the dotted grip handle below to expand or shrink"
            bind:value={notesText}
          />
        </GroupBox>

        <GroupBox title="Path">
          <TextInput
            value=""
            placeholder="Type path (e.g. ~/ or /tmp/) and press Tab to autocomplete…"
            label="Path"
          />
        </GroupBox>

        <GroupBox title="Auto save">
          <div class="cui-cluster">
            <div class="cui-grow">
              <TextInput
                value={autoSaveText}
                placeholder="Write a note"
                oninput={(e) => stageAutoSave(e.currentTarget.value)}
              />
            </div>
            <SmallButton onclick={flushAutoSave}>Save now</SmallButton>
          </div>
          <span class="cui-caption">{autoSaveStatus}</span>
        </GroupBox>

        <GroupBox title="Status">
          <span class="components-tab__status-line" data-kind={statusKind}>{statusDisplay}</span>
          <div class="components-tab__status-actions">
            <Button
              onclick={() => {
                statusKind = "success";
                statusDisplay = "Changes saved.";
              }}>Success</Button
            >
            <Button
              onclick={() => {
                statusKind = "warning";
                statusDisplay = "Some artwork is missing.";
              }}>Warning</Button
            >
            <Button
              onclick={() => {
                statusKind = "error";
                statusDisplay = "Connection refused.";
              }}>Error</Button
            >
            <Button
              onclick={() => {
                statusKind = "neutral";
                statusDisplay = "No changes to save.";
              }}>Neutral</Button
            >
          </div>
        </GroupBox>

        <GroupBox title="Search">
          <SearchBar bind:value={searchFilter} placeholder="Filter records" compact />
          <div class="components-tab__search-list">
            <StandardListView
              items={filteredSearchRecords}
              onActivate={(item) => onStatus?.(`Selected ${item.title}`)}
            />
          </div>
        </GroupBox>

        <GroupBox title="Inset panels">
          <InsetPanel>
            <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><circle cx="12" cy="12" r="10"/><path d="M12 16v-4"/><path d="M12 8h.01"/></svg>
            <span class="cui-caption cui-grow">Media index is up to date</span>
            <SmallButton variant="panelButton" onclick={() => onStatus?.("Details")}>
              Details
            </SmallButton>
          </InsetPanel>
          <InsetPanel>
            <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m6 14 1.5-2.9A2 2 0 0 1 9.24 10H20a2 2 0 0 1 1.94 2.5l-1.54 6a2 2 0 0 1-1.95 1.5H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h3.9a2 2 0 0 1 1.69.9l.81 1.2a2 2 0 0 0 1.67.9H18a2 2 0 0 1 2 2v2"/></svg>
            <span class="cui-caption">Media folder</span>
            <span class="cui-divider-v"></span>
            <span class="cui-caption cui-grow">~/Videos</span>
            <SmallButton
              variant="panelButton"
              onclick={async () => {
                const chosen = await bridge.chooseDirectory("Select Media Folder");
                if (chosen) {
                  pathValue = chosen;
                  onStatus?.(`Chosen folder: ${chosen}`);
                }
              }}
            >
              Browse
            </SmallButton>
          </InsetPanel>
          <InsetPanel>
            <SmallButton variant="panelButton" onclick={() => onStatus?.("Refresh")}>
              Refresh
            </SmallButton>
            <span class="cui-divider-v"></span>
            <SmallButton variant="panelButton" onclick={() => onStatus?.("Rebuild index")}>
              Rebuild index
            </SmallButton>
            <span class="cui-divider-v"></span>
            <SmallButton variant="panelButton" onclick={() => onStatus?.("Settings")}>
              Settings
            </SmallButton>
          </InsetPanel>
        </GroupBox>
      </div>
    {/snippet}
  </SplitPane>
</div>

<style>
  .components-tab {
    height: 100%;
    padding: var(--primitive-spacing-8);
  }

  .components-tab__left {
    height: 100%;
    padding-right: var(--primitive-spacing-4);
  }

  .components-tab__right {
    height: 100%;
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-12);
    padding: var(--primitive-spacing-8);
  }

  /* QListView rows: plain text, 19px pitch, no card chrome. */
  .components-tab :global(.cui-listview__row-outer) {
    padding: 0;
  }

  .components-tab :global(.cui-listview__card) {
    background: transparent;
    border: 0;
    border-radius: 0;
    padding-inline: var(--primitive-spacing-8);
  }

  .components-tab :global(.cui-listview__title) {
    font-size: var(--semantic-font-size-sm);
    font-weight: var(--primitive-font-weight-normal);
  }

  .components-tab :global(.cui-listview__card[data-selected="true"]) {
    background: var(--semantic-color-surface-selection);
  }

  .components-tab__detail {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    height: 100%;
    padding: var(--primitive-spacing-8);
  }

  .components-tab__status-actions {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--primitive-spacing-8);
  }

  .components-tab__detail-title {
    color: var(--semantic-color-accent-primary);
    font-size: var(--semantic-font-size-md);
    font-weight: var(--primitive-font-weight-bold);
  }

  .components-tab__detail-body {
    flex: 1 1 auto;
    border: none;
    outline: none;
    resize: none;
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
  }

  .components-tab__search-list {
    height: 150px;
  }

  .components-tab__status-line {
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-secondary);
  }

  .components-tab__status-line[data-kind="success"] {
    color: var(--semantic-color-accent-success-hover);
  }

  .components-tab__status-line[data-kind="warning"] {
    color: var(--semantic-color-accent-warning-hover);
  }

  .components-tab__status-line[data-kind="error"] {
    color: var(--semantic-color-accent-danger-hover);
  }
</style>
