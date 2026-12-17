<script module lang="ts">
  export type IssueSeverity = "warning" | "error";

  export interface IssueEntry {
    key: string;
    severity: IssueSeverity;
    summary: string;
    detail: string;
    count: number;
    lastSeen: string;
  }
</script>

<script lang="ts">
  import { AlertCircle, AlertTriangle } from "@lucide/svelte";
  import Dialog from "./Dialog.svelte";
  import Button from "./Button.svelte";
  import SplitPane from "./SplitPane.svelte";
  import CodeTextEdit from "./CodeTextEdit.svelte";

  type Props = {
    open?: boolean;
    issues: IssueEntry[];
    onCopyAll?: (report: string) => void;
    onDismissAll?: () => void;
  };

  let { open = $bindable(false), issues, onCopyAll, onDismissAll }: Props = $props();

  let selectedKey = $state("");

  const sorted = $derived(
    [...issues].sort((a, b) => {
      if (a.severity === b.severity) return 0;
      return a.severity === "error" ? -1 : 1;
    }),
  );

  const selected = $derived(
    sorted.find((i) => i.key === selectedKey) ?? sorted[0] ?? null,
  );

  function formatReport(issue: IssueEntry): string {
    const label = issue.severity === "error" ? "Error" : "Warning";
    const countPart = issue.count > 1 ? ` (x${issue.count})` : "";
    const detailPart = issue.detail ? `\n\n${issue.detail}` : "";
    return `[${label}] ${issue.summary}${countPart}\nLast seen: ${issue.lastSeen}${detailPart}`;
  }
</script>

<Dialog
  bind:open
  title="Issues"
  description="The application reported the following issues. Select one to see the full report."
>
  <div class="cui-issues-split">
    <SplitPane direction="horizontal" defaultSize={40}>
      {#snippet first()}
        <div class="cui-panel cui-issues-list">
          {#each sorted as issue (issue.key)}
            <button
              type="button"
              class="cui-issue-row"
              data-selected={selected?.key === issue.key}
              onclick={() => (selectedKey = issue.key)}
            >
              <span
                class="cui-issue-icon"
                data-severity={issue.severity}
              >
                {#if issue.severity === "error"}
                  <AlertCircle size={14} />
                {:else}
                  <AlertTriangle size={14} />
                {/if}
              </span>
              <span class="cui-issue-summary">{issue.summary}</span>
            </button>
          {/each}
          {#if sorted.length === 0}
            <div class="cui-caption cui-issues-empty">No open issues.</div>
          {/if}
        </div>
      {/snippet}
      {#snippet second()}
        <CodeTextEdit
          value={selected ? formatReport(selected) : ""}
          readonly={true}
          lineNumbersVisible={false}
        />
      {/snippet}
    </SplitPane>
  </div>
  {#snippet footer()}
    <Button
      onclick={() => {
        const report = sorted.map(formatReport).join("\n\n");
        if (report) onCopyAll?.(report);
      }}
    >
      Copy All
    </Button>
    <Button
      onclick={() => {
        onDismissAll?.();
        open = false;
      }}
    >
      Dismiss
    </Button>
  {/snippet}
</Dialog>

<style>
  .cui-issues-split {
    height: 300px;
  }

  .cui-issues-list {
    height: 100%;
    padding: 4px;
    overflow-y: auto;
    display: flex;
    flex-direction: column;
    gap: 2px;
  }

  .cui-issue-row {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 5px 8px;
    border-radius: var(--primitive-radius-xs);
    text-align: left;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-issue-row[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-issue-icon[data-severity="error"] {
    color: var(--semantic-color-accent-danger);
  }

  .cui-issue-icon[data-severity="warning"] {
    color: var(--semantic-color-accent-warning);
  }

  .cui-issue-summary {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-issues-empty {
    padding: 12px;
    text-align: center;
  }
</style>
