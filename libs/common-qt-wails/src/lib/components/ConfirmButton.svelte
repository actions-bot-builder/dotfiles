<script lang="ts">
  import { onDestroy } from "svelte";
  import SmallButton from "./SmallButton.svelte";
  import type { ButtonVariant } from "./Button.svelte";

  type Props = {
    text: string;
    confirmText?: string;
    confirmTimeoutMs?: number;
    confirmVariant?: ButtonVariant;
    disabled?: boolean;
    onConfirmed?: () => void;
    class?: string;
  };

  let {
    text,
    confirmText = "Confirm",
    confirmTimeoutMs = 3000,
    confirmVariant = "danger",
    disabled = false,
    onConfirmed,
    class: className = "",
  }: Props = $props();

  let confirming = $state(false);
  let timer: ReturnType<typeof setTimeout> | null = null;

  function reset() {
    if (timer) {
      clearTimeout(timer);
      timer = null;
    }
    confirming = false;
  }

  function handleClick() {
    if (confirming) {
      reset();
      onConfirmed?.();
      return;
    }
    confirming = true;
    if (confirmTimeoutMs > 0) {
      timer = setTimeout(reset, confirmTimeoutMs);
    }
  }

  onDestroy(reset);
</script>

<SmallButton
  {disabled}
  variant={confirming ? confirmVariant : "default"}
  class={className}
  onclick={handleClick}
>
  {confirming ? confirmText : text}
</SmallButton>
