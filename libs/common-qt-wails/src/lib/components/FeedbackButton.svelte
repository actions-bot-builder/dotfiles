<script lang="ts">
  import { onDestroy } from "svelte";
  import Button, { type ButtonVariant } from "./Button.svelte";

  type Props = {
    text: string;
    feedbackText?: string;
    resetTimeoutMs?: number;
    feedbackVariant?: ButtonVariant;
    compact?: boolean;
    disabled?: boolean;
    onclick?: () => void;
    class?: string;
  };

  let {
    text,
    feedbackText = "Copied!",
    resetTimeoutMs = 1500,
    feedbackVariant = "success",
    compact = true,
    disabled = false,
    onclick,
    class: className = "",
  }: Props = $props();

  let showingFeedback = $state(false);
  let timer: ReturnType<typeof setTimeout> | null = null;

  function reset() {
    if (timer) {
      clearTimeout(timer);
      timer = null;
    }
    showingFeedback = false;
  }

  function handleClick() {
    onclick?.();
    showingFeedback = true;
    if (timer) clearTimeout(timer);
    if (resetTimeoutMs > 0) {
      timer = setTimeout(reset, resetTimeoutMs);
    }
  }

  onDestroy(reset);
</script>

<Button
  {compact}
  {disabled}
  variant={showingFeedback ? feedbackVariant : "default"}
  class={className}
  onclick={handleClick}
>
  {showingFeedback ? feedbackText : text}
</Button>
