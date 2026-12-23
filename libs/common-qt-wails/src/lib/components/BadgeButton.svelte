<script lang="ts">
  import type { HTMLButtonAttributes } from "svelte/elements";
  import type { Snippet } from "svelte";
  import SmallButton from "./SmallButton.svelte";
  import type { ButtonVariant } from "./Button.svelte";

  type Props = Omit<HTMLButtonAttributes, "checked"> & {
    variant?: ButtonVariant;
    changesPending?: boolean;
    children?: Snippet;
  };

  let { changesPending = false, children, ...rest }: Props = $props();
</script>

<SmallButton {...rest} {changesPending}>
  {@render children?.()}
</SmallButton>
