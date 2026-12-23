<script module lang="ts">
  export interface ApiErrorInfo {
    httpStatus: number;
    endpoint: string;
    method: string;
    errorCode: string;
    message: string;
    rawResponse: string;
  }
</script>

<script lang="ts">
  import Dialog from "./Dialog.svelte";
  import Button from "./Button.svelte";
  import CodeTextEdit from "./CodeTextEdit.svelte";

  type Props = {
    open?: boolean;
    error: ApiErrorInfo;
    onCopy?: (report: string) => void;
  };

  let { open = $bindable(false), error, onCopy }: Props = $props();

  const statusText = $derived(
    error.httpStatus > 0 ? `HTTP ${error.httpStatus}` : "Network error",
  );

  const reportText = $derived(
    `${statusText}\n${error.method} ${error.endpoint}\nCode: ${error.errorCode}\nMessage: ${error.message}\n\n${error.rawResponse}`,
  );
</script>

<Dialog bind:open title="Request Details">
  <div class="cui-err-summary cui-selectable">
    <div><strong>{statusText}</strong> {error.method} {error.endpoint}</div>
    {#if error.errorCode}
      <div class="cui-caption">Code: {error.errorCode}</div>
    {/if}
    <div>{error.message}</div>
  </div>
  <div class="cui-err-raw">
    <CodeTextEdit value={error.rawResponse} readonly={true} lineNumbersVisible={false} />
  </div>
  {#snippet footer()}
    <Button onclick={() => onCopy?.(reportText)}>Copy Full Error Report</Button>
    <Button variant="primary" onclick={() => (open = false)}>Close</Button>
  {/snippet}
</Dialog>

<style>
  .cui-err-summary {
    display: flex;
    flex-direction: column;
    gap: 3px;
    font-size: var(--semantic-font-size-base);
    color: var(--semantic-color-text-primary);
  }

  .cui-err-raw {
    height: 220px;
  }
</style>
