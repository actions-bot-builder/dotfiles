<script lang="ts">
  type Props = {
    value: number;
    class?: string;
  };

  let { value, class: className = "" }: Props = $props();

  // QLCDNumber in the flat segment style: seven lit bars per digit on the
  // window surface, drawn tall and narrow at the 13px UI scale.
  const SEGMENT_PATHS: Record<string, string> = {
    a: "M2 1 H8",
    b: "M9 2 V7",
    c: "M9 9 V14",
    d: "M2 15 H8",
    e: "M1 9 V14",
    f: "M1 2 V7",
    g: "M2 8 H8",
  };

  const DIGIT_SEGMENTS: Record<string, string> = {
    "0": "abcdef",
    "1": "bc",
    "2": "abged",
    "3": "abgcd",
    "4": "fgbc",
    "5": "afgcd",
    "6": "afgecd",
    "7": "abc",
    "8": "abcdefg",
    "9": "abcdfg",
    "-": "g",
  };

  let text = $derived(String(Math.round(value)));
</script>

<div
  class="cui-lcd {className}"
  data-cui-component="LcdNumber"
  role="img"
  aria-label={text}
>
  {#each [...text] as character, index (index)}
    <svg
      class="cui-lcd__digit"
      viewBox="0 0 10 16"
      aria-hidden="true"
      data-character={character}
    >
      {#each [...(DIGIT_SEGMENTS[character] ?? "")] as segment (segment)}
        <path d={SEGMENT_PATHS[segment]} />
      {/each}
    </svg>
  {/each}
</div>

<style>
  .cui-lcd {
    display: inline-flex;
    align-items: center;
    justify-content: flex-end;
    gap: var(--component-lcd-digit-gap);
    min-width: var(--component-lcd-min-width);
    height: var(--component-lcd-height);
    padding-inline: var(--component-lcd-padding-inline);
    color: var(--component-lcd-foreground);
    background: var(--component-lcd-background);
  }

  .cui-lcd__digit {
    flex: 0 0 auto;
    width: var(--component-lcd-digit-width);
    height: var(--component-lcd-digit-height);
    stroke: currentColor;
    stroke-width: var(--component-lcd-segment-thickness);
    stroke-linecap: round;
    fill: none;
  }
</style>
