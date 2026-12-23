<script lang="ts">
  import { tintedSurface } from "../utilities/color";
  import { themeColor, themeStore } from "../utilities/theme.svelte";
  import type { ApiErrorInfo } from "./ErrorDetailsDialog.svelte";

  type Props = {
    error: ApiErrorInfo;
    onclick?: (error: ApiErrorInfo) => void;
    class?: string;
  };

  let { error, onclick, class: className = "" }: Props = $props();

  const colors = $derived.by(() => {
    void themeStore.config;
    return {
      bg: tintedSurface(themeColor("Error"), 0.18, themeColor("WindowBackground")),
      border: themeColor("ErrorText"),
    };
  });
</script>

<button
  type="button"
  class="cui-error-toast {className}"
  data-cui-component="ErrorToast"
  style:background-color={colors.bg}
  style:border-color={colors.border}
  onclick={() => onclick?.(error)}
>
  {error.message || "Request failed"}
</button>

<style>
  .cui-error-toast {
    width: 100%;
    text-align: left;
    padding: 8px 10px;
    border-radius: var(--semantic-geometry-radius-sm);
    border: 1px solid;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    cursor: pointer;
  }
</style>
