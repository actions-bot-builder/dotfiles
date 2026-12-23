<script lang="ts">
  import { bridge } from "../../platform/bridge";
  import {
    Button,
    ConfirmButton,
    Dialog,
    ErrorDetailsDialog,
    ErrorToast,
    FeedbackButton,
    FooterPanel,
    GroupBox,
    InsetPanel,
    IssuesDialog,
    PathListEditor,
    PreviewDialog,
    ShortcutHelpDialog,
    TagChipEditor,
    Toast,
    ToastStack,
    TextInput,
    UiSettingsDialog,
    UndoToast,
    type ApiErrorInfo,
    type IssueEntry,
    type ShortcutEntry,
    type ToastSeverity,
  } from "commonui-svelte";

  type DialogKind = "info" | "confirm" | "danger";

  interface PostedToast {
    id: number;
    severity: ToastSeverity;
    heading: string;
    body: string;
  }

  let open = $state(false);
  let kind = $state<DialogKind>("info");
  let toasts = $state<PostedToast[]>([]);
  let nextId = 1;
  let heading = $state("Unsaved changes");
  let message = $state("This folder has edits that have not been written to disk.");
  let issuesOpen = $state(false);
  let errorDetailsOpen = $state(false);
  let shortcutsOpen = $state(false);
  let uiSettingsOpen = $state(false);
  let previewOpen = $state(false);
  let uiScalePercent = $state(100);
  let tags = $state(["CORE", "UI"]);
  let paths = $state(["~/Videos", "~/Music"]);

  const sampleError: ApiErrorInfo = {
    httpStatus: 422,
    endpoint: "/api/items",
    method: "POST",
    errorCode: "VALIDATION_ERROR",
    message: "Field 'title' must be non-empty UTF-8 string",
    rawResponse: JSON.stringify({ error: "Unprocessable Entity", field: "title" }, null, 2),
  };

  const sampleIssues: IssueEntry[] = [
    {
      key: "network:refresh",
      severity: "error",
      summary: "HTTP 502 GET /api/v1/library",
      detail: "Code: bad_gateway\nMessage: The server did not answer in time.",
      count: 2,
      lastSeen: "2025-11-19T15:41:00Z",
    },
    {
      key: "art:missing",
      severity: "warning",
      summary: "Some artwork is missing",
      detail: "Artwork could not be found for three items.",
      count: 1,
      lastSeen: "2025-11-19T15:40:00Z",
    },
  ];

  const shortcuts: ShortcutEntry[] = [
    { keys: "Ctrl+F", description: "Focus search" },
    { keys: "Ctrl+S", description: "Save configuration" },
    { keys: "Esc", description: "Close active popover or dialog" },
  ];

  const copy: Record<DialogKind, { title: string; description: string }> = {
    info: { title: "About CommonUI", description: "A Wails v3 front end painted from the same DTCG tokens as the Qt style." },
    confirm: { title: "Apply theme?", description: "The gallery will re-read the token set and repaint." },
    danger: { title: "Delete folder", description: "This removes the folder and its 168 tracks from the library." },
  };

  function post(severity: ToastSeverity, title: string, body: string) {
    toasts = [...toasts, { id: nextId++, severity, heading: title, body }];
  }

  function dismiss(id: number) {
    toasts = toasts.filter((toast) => toast.id !== id);
  }
</script>

<div class="dialogs">
  <GroupBox title="QDialog Variants">
    <div class="cui-cluster">
      <Button
        onclick={() => {
          kind = "info";
          open = true;
        }}>Information</Button
      >
      <Button
        variant="success"
        onclick={() => {
          kind = "confirm";
          open = true;
        }}>Confirm</Button
      >
      <Button
        variant="danger"
        onclick={() => {
          kind = "danger";
          open = true;
        }}>Destructive</Button
      >
    </div>
    <TextInput bind:value={heading} label="Toast heading" />
    <TextInput bind:value={message} label="Toast body" />
    <span class="cui-caption"
      >The dialog keeps the QDialog title row and footer strip; Escape and the close cell dismiss
      it.</span
    >
  </GroupBox>

  <GroupBox title="InAppToast / ErrorToast">
    <div class="cui-cluster">
      <Button compact onclick={() => post("info", heading, message)}>Info</Button>
      <Button compact variant="success" onclick={() => post("success", heading, message)}
        >Success</Button
      >
      <Button compact variant="warning" onclick={() => post("warning", heading, message)}
        >Warning</Button
      >
      <Button compact variant="danger" onclick={() => post("error", heading, message)}>Error</Button
      >
      <Button compact variant="flat" onclick={() => (toasts = [])}>Clear all</Button>
    </div>
    <div class="stack-preview">
      {#each toasts.slice(-3) as toast (toast.id)}
        <Toast
          severity={toast.severity}
          heading={toast.heading}
          body={toast.body}
          ondismiss={() => dismiss(toast.id)}
        />
      {:else}
        <span class="cui-caption">No toast posted yet.</span>
      {/each}
    </div>
    <span class="cui-caption"
      >Each toast is the plain surface with a 4px severity stripe; the error variant reads as
      InAppToast's alert role.</span
    >
  </GroupBox>

  <GroupBox title="Desktop Dialogs, Error & Undo Toasts">
    <div class="cui-cluster">
      <Button compact onclick={() => (issuesOpen = true)}>Issues Dialog</Button>
      <Button compact onclick={() => (errorDetailsOpen = true)}>Error Details</Button>
      <Button compact onclick={() => (shortcutsOpen = true)}>Shortcuts</Button>
      <Button compact onclick={() => (uiSettingsOpen = true)}>UI Settings</Button>
      <Button compact onclick={() => (previewOpen = true)}>Preview</Button>
    </div>
    <div class="cui-cluster">
      <ConfirmButton
        text="Remove item"
        confirmText="Confirm remove"
        onConfirmed={() => post("warning", "Item removed", "Undo toast action confirmed.")}
      />
      <FeedbackButton text="Copy report" feedbackText="Copied!" />
    </div>
    <UndoToast
      title="Track 01"
      onUndo={() => post("info", "Restored", "Track 01 was restored.")}
    />
    <ErrorToast error={sampleError} onclick={() => (errorDetailsOpen = true)} />
  </GroupBox>

  <GroupBox title="Footer Panels, Tags & Path Lists">
    <FooterPanel>
      {#snippet left()}
        <span class="cui-caption">Media</span>
        <span class="cui-divider-v"></span>
        <span class="cui-caption">Library</span>
      {/snippet}
      {#snippet right()}
        <Button compact variant="panelButton" onclick={() => (issuesOpen = true)}>Issues</Button>
      {/snippet}
    </FooterPanel>
    <InsetPanel>
      <span class="cui-caption">Index up to date</span>
      <span class="cui-divider-v"></span>
      <span class="cui-caption">UI scale: {uiScalePercent}%</span>
    </InsetPanel>
    <TagChipEditor bind:tags suggestions={["CORE", "UI", "DESKTOP", "AUDIO"]} allowCustomTags />
    <PathListEditor
      bind:paths
      title="Watch folders"
      viewHeight={72}
      onBrowse={async () => await bridge.chooseDirectory("Select Watch Folder")}
    />
  </GroupBox>
</div>

{#if issuesOpen}
  <IssuesDialog bind:open={issuesOpen} issues={sampleIssues} />
{/if}
{#if errorDetailsOpen}
  <ErrorDetailsDialog bind:open={errorDetailsOpen} error={sampleError} />
{/if}
{#if shortcutsOpen}
  <ShortcutHelpDialog bind:open={shortcutsOpen} entries={shortcuts} />
{/if}
{#if uiSettingsOpen}
  <UiSettingsDialog bind:open={uiSettingsOpen} bind:percent={uiScalePercent} />
{/if}
{#if previewOpen}
  <PreviewDialog bind:open={previewOpen} title="Preview" />
{/if}

{#if open}
  <Dialog
    bind:open
    title={copy[kind].title}
    description={copy[kind].description}
    onOpenChange={(next) => (open = next)}
  >
    {#snippet children()}
      <div class="dialog__body">
        <span class="cui-body">{message}</span>
        <span class="cui-caption"
          >Rendered by Bits UI's dialog, styled with the QDialog tokens.</span
        >
      </div>
    {/snippet}
    {#snippet footer()}
      <Button compact onclick={() => (open = false)}>Cancel</Button>
      <Button
        compact
        variant={kind === "danger" ? "danger" : "success"}
        onclick={() => {
          open = false;
          post(
            kind === "danger" ? "error" : "success",
            copy[kind].title,
            kind === "danger" ? "Folder deleted." : "Applied.",
          );
        }}
      >
        {kind === "danger" ? "Delete" : "OK"}
      </Button>
    {/snippet}
  </Dialog>
{/if}

<ToastStack>
  {#each toasts as toast (toast.id)}
    <Toast
      severity={toast.severity}
      heading={toast.heading}
      body={toast.body}
      ondismiss={() => dismiss(toast.id)}
    />
  {/each}
</ToastStack>

<style>
  .dialogs {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(380px, 1fr));
    gap: var(--primitive-spacing-12);
    align-items: start;
    padding: var(--primitive-spacing-12);
  }

  .stack-preview {
    display: flex;
    flex-direction: column;
    gap: var(--component-popover-toast-stack-spacing);
    min-height: 60px;
    padding: var(--primitive-spacing-8);
    border: var(--semantic-geometry-border-width) dashed var(--semantic-color-border-subtle);
    border-radius: var(--primitive-radius-sm);
  }

  .dialog__body {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
  }
</style>
