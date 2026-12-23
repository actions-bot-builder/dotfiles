<script lang="ts">
  import { tokens } from "../tokens/tokens";

  type Props = {
    value?: number;
    min?: number;
    max?: number;
    onchange?: (value: number) => void;
    class?: string;
  };

  let {
    value = $bindable(65),
    min = 0,
    max = 100,
    onchange,
    class: className = "",
  }: Props = $props();

  let dragging = $state(false);
  let svgEl = $state<SVGSVGElement | null>(null);

  // QDial's notched Fusion face: a 270-degree notch ring around a round body
  // and a narrow pointer. The gallery's 65 sits upper-left, so the sweep runs
  // from the lower right to the lower left as the value grows.
  const size = Number(tokens["component.dial.control-size"]);
  const centre = size / 2;
  const notchCount = Number(tokens["component.dial.notch-count"]);
  const notchInner = Number(tokens["component.dial.notch-inner-radius"]);
  const notchOuter = notchInner + Number(tokens["component.dial.notch-length"]);
  const bodyRadius = Number(tokens["component.dial.body-radius"]);
  const pointerLength = Number(tokens["component.dial.pointer-length"]);

  let fraction = $derived(max > min ? (value - min) / (max - min) : 0);

  function angleOf(share: number) {
    return ((135 - share * 270) * Math.PI) / 180;
  }

  function point(angle: number, radius: number) {
    return {
      x: centre + Math.sin(angle) * radius,
      y: centre - Math.cos(angle) * radius,
    };
  }

  let notches = $derived(
    Array.from({ length: notchCount }, (_, index) => {
      const angle = angleOf(index / (notchCount - 1));
      const inner = point(angle, notchInner);
      const outer = point(angle, notchOuter);
      return { inner, outer };
    }),
  );

  let pointer = $derived.by(() => {
    const angle = angleOf(fraction);
    const left = point(angle - 0.12, pointerLength);
    const right = point(angle + 0.12, pointerLength);
    return `M ${centre} ${centre} L ${left.x} ${left.y} L ${right.x} ${right.y} Z`;
  });

  function updateFromPointer(clientX: number, clientY: number) {
    if (!svgEl) return;
    const rect = svgEl.getBoundingClientRect();
    const originX = rect.left + rect.width / 2;
    const originY = rect.top + rect.height / 2;
    let degrees = (Math.atan2(clientX - originX, originY - clientY) * 180) / Math.PI;
    if (degrees < -135) degrees = -135;
    if (degrees > 135) degrees = 135;
    const share = (135 - degrees) / 270;
    value = Math.round(min + share * (max - min));
    onchange?.(value);
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex -->
<svg
  bind:this={svgEl}
  class="cui-dial {className}"
  data-cui-component="Dial"
  width={size}
  height={size}
  viewBox="0 0 {size} {size}"
  role="slider"
  tabindex={0}
  aria-label="Dial"
  aria-valuemin={min}
  aria-valuemax={max}
  aria-valuenow={value}
  onpointerdown={(e) => {
    dragging = true;
    (e.currentTarget as Element).setPointerCapture?.(e.pointerId);
    updateFromPointer(e.clientX, e.clientY);
  }}
  onpointermove={(e) => {
    if (dragging) updateFromPointer(e.clientX, e.clientY);
  }}
  onpointerup={() => (dragging = false)}
  onkeydown={(e) => {
    if (e.key === "ArrowUp" || e.key === "ArrowRight") {
      e.preventDefault();
      value = Math.min(max, value + 1);
      onchange?.(value);
    } else if (e.key === "ArrowDown" || e.key === "ArrowLeft") {
      e.preventDefault();
      value = Math.max(min, value - 1);
      onchange?.(value);
    }
  }}
>
  {#each notches as notch, index (index)}
    <line
      class="cui-dial__notch"
      x1={notch.inner.x}
      y1={notch.inner.y}
      x2={notch.outer.x}
      y2={notch.outer.y}
      stroke-width={tokens["component.dial.notch-width"]}
    />
  {/each}
  <circle
    cx={centre}
    cy={centre}
    r={bodyRadius}
    fill="var(--component-dial-body-color)"
    stroke="var(--component-dial-body-border)"
    stroke-width="1.2"
  />
  <path class="cui-dial__pointer" d={pointer} />
</svg>

<style>
  .cui-dial {
    cursor: grab;
    flex-shrink: 0;
  }

  .cui-dial__notch {
    stroke: var(--component-dial-notch-color);
    stroke-linecap: round;
  }

  .cui-dial__pointer {
    fill: var(--component-dial-pointer-color);
  }
</style>
