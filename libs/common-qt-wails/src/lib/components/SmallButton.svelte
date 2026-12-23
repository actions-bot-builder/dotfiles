<script lang="ts">
  import type { HTMLButtonAttributes } from "svelte/elements";
  import type { Snippet } from "svelte";
  import Button, { type ButtonVariant } from "./Button.svelte";

  type Props = Omit<HTMLButtonAttributes, "checked"> & {
    variant?: ButtonVariant;
    checkable?: boolean;
    checked?: boolean;
    changePending?: boolean;
    changesPending?: boolean;
    segment?: "none" | "first" | "middle" | "last";
    segmentToggleColor?: string;
    instanceFill?: string;
    instanceBorder?: string;
    instanceInk?: string;
    textAlign?: "center" | "left";
    hasMenu?: boolean;
    children?: Snippet;
  };

  let { checked = $bindable(false), children, ...rest }: Props = $props();
</script>

<Button {...rest} bind:checked compact={true}>
  {@render children?.()}
</Button>
