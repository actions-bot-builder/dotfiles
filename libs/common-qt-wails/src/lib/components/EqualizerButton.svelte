<script lang="ts">
  import { SlidersVertical } from "@lucide/svelte";
  import BadgeButton from "./BadgeButton.svelte";

  type Props = {
    active?: boolean;
    onclick?: () => void;
    class?: string;
  };

  let { active = false, onclick, class: className = "" }: Props = $props();
</script>

<BadgeButton
  changesPending={active}
  title="Equalizer"
  aria-label="Equalizer"
  class={className}
  {onclick}
>
  <SlidersVertical size={14} />
</BadgeButton>
