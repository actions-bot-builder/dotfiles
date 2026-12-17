<script lang="ts">
  import {
    Button,
    ColorPickerDialog,
    Dialog,
    ErrorDetailsDialog,
    IssuesDialog,
    PreviewDialog,
    SettingsDialogBase,
    ShortcutHelpDialog,
    TextInput,
    UiSettingsDialog,
    type ApiErrorInfo,
    type IssueEntry,
    type ShortcutEntry,
  } from "commonui-svelte";
  import ThemeEditorModal from "../gallery/components/ThemeEditorModal.svelte";
  import ComponentDebugModal from "../gallery/components/ComponentDebugModal.svelte";

  // Dialogs portal to the body, so their capture is the whole fixed viewport
  // rather than a canvas element.
  let { modal }: { modal: string } = $props();

  const issues: IssueEntry[] = [
    {
      key: "issue_1",
      severity: "error",
      summary: "Metadata unavailable",
      detail: "The catalog could not be reached. Try again.",
      count: 2,
      lastSeen: "2025-11-19T15:41:00Z",
    },
    {
      key: "issue_2",
      severity: "warning",
      summary: "Some artwork is missing",
      detail: "Artwork could not be found for three items.",
      count: 3,
      lastSeen: "2025-11-19T15:38:00Z",
    },
  ];

  const error: ApiErrorInfo = {
    httpStatus: 503,
    endpoint: "/api/items",
    method: "GET",
    errorCode: "unavailable",
    message: "The service is not responding.",
    rawResponse: '{"error":"unavailable","retry":true}',
  };

  const shortcuts: ShortcutEntry[] = [
    { keys: "Ctrl+O", description: "Open a record" },
    { keys: "Ctrl+S", description: "Save the current note" },
    { keys: "Ctrl+F", description: "Filter the list" },
    { keys: "Esc", description: "Close the dialog" },
  ];
</script>

{#if modal === "theme-editor"}
  <ThemeEditorModal open={true} />
{:else if modal === "issues-dialog"}
  <IssuesDialog open={true} {issues} />
{:else if modal === "component-debug"}
  <!-- The debug tree scans live `data-cui-component` nodes, so seed two with
       explicit geometry; the dialog's own subtree is excluded by the scanner. -->
  <div class="debug-seed">
    <div class="seed-node" data-cui-component="SeedCard" style:width="160px" style:height="48px">
      Seed card
    </div>
    <div class="seed-node" data-cui-component="SeedField" style:width="160px" style:height="26px">
      Seed field
    </div>
  </div>
  <ComponentDebugModal open={true} />
{:else if modal === "error-details"}
  <ErrorDetailsDialog open={true} {error} />
{:else if modal === "shortcut-help"}
  <ShortcutHelpDialog open={true} entries={shortcuts} />
{:else if modal === "ui-settings"}
  <UiSettingsDialog open={true} percent={125} />
{:else if modal === "color-picker"}
  <ColorPickerDialog open={true} initialColor="#94b4ea" showAlpha={true} />
{:else if modal === "preview-dialog"}
  <PreviewDialog open={true} title="Preview" subtitle="Click or press Esc to close" />
{:else if modal === "settings-dialog"}
  <SettingsDialogBase
    open={true}
    title="Preferences"
    tabs={[
      { value: "general", label: "General" },
      { value: "advanced", label: "Advanced" },
    ]}
  >
    {#snippet tabContent(id)}
      <div class="settings-fixture">
        {#if id === "general"}
          <p class="cui-caption">Library folder and startup behaviour.</p>
          <TextInput value="/home/testuser/Music" readonly />
        {:else}
          <p class="cui-caption">Cache and indexing limits.</p>
          <TextInput value="512 MB" readonly />
        {/if}
      </div>
    {/snippet}
  </SettingsDialogBase>
{:else if modal === "issues-empty"}
  <IssuesDialog open={true} issues={[]} />
{:else if modal === "dialog-basic"}
  <Dialog
    open={true}
    title="Rename collection"
    description="Choose a new name for this collection."
  >
    <TextInput value="Late Night" />
    {#snippet footer()}
      <Button>Cancel</Button>
      <Button variant="primary">Save</Button>
    {/snippet}
  </Dialog>
{:else}
  <span class="snapshot-unknown">unknown modal {modal}</span>
{/if}
