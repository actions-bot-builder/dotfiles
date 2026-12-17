<script lang="ts">
  type Props = {
    value?: number;
    min?: number;
    max?: number;
    caption?: string;
    vertical?: boolean;
    indeterminate?: boolean;
    showValue?: boolean;
    label?: string;
  };

  let {
    value = 0,
    min = 0,
    max = 1,
    caption = "",
    vertical = false,
    indeterminate = false,
    showValue,
    label = "Progress",
  }: Props = $props();

  let fraction = $derived.by(() => {
    const span = max - min;
    if (span <= 0) return 0;
    return Math.min(1, Math.max(0, (value - min) / span));
  });

  let percent = $derived(Math.round(fraction * 100));
  let withValue = $derived(showValue ?? (!vertical && !indeterminate));
</script>

<!-- QProgressBar is not painted by the shared proxy style, so the Qt gallery
     shows the Fusion widget: a sunken groove with 7px highlight chunks and a
     1px light frame. The chunks are a repeating gradient so the fill keeps its
     pitch at any width. -->
<div
  class="cui-progress"
  data-cui-component="ProgressBar"
  data-vertical={vertical ? "true" : "false"}
  data-indeterminate={indeterminate ? "true" : "false"}
>
  {#if caption}
    <span class="cui-progress__caption">{caption}</span>
  {/if}
  <div
    class="cui-progress__track"
    role="progressbar"
    aria-label={caption || label}
    aria-valuemin={min}
    aria-valuemax={max}
    aria-valuenow={indeterminate ? undefined : percent}
  >
    <span
      class="cui-progress__fill"
      class:cui-progress__fill--indeterminate={indeterminate}
      style:width={vertical ? undefined : indeterminate ? undefined : `${fraction * 100}%`}
      style:height={vertical ? (indeterminate ? undefined : `${fraction * 100}%`) : undefined}
    ></span>
    {#if withValue}
      <span class="cui-progress__value">{percent}%</span>
    {/if}
  </div>
</div>

<style>
  .cui-progress {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    width: 100%;
  }

  .cui-progress[data-vertical="true"] {
    flex-direction: column;
    width: var(--component-progress-vertical-width);
    height: var(--component-slider-vertical-length);
  }

  .cui-progress__caption {
    flex: 0 0 auto;
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    white-space: nowrap;
  }

  .cui-progress__track {
    position: relative;
    flex: 1 1 auto;
    min-width: 0;
    height: var(--component-progress-height);
    background: var(--component-progress-track-color);
    box-shadow:
      inset var(--component-progress-frame-width) 0 0 var(--component-progress-frame-color),
      inset 0 calc(-1 * var(--component-progress-frame-width)) 0
        var(--component-progress-frame-color);
    overflow: hidden;
  }

  .cui-progress[data-vertical="true"] .cui-progress__track {
    width: 100%;
    height: 100%;
    box-shadow:
      inset var(--component-progress-frame-width) 0 0 var(--component-progress-frame-color),
      inset 0 var(--component-progress-frame-width) 0 var(--component-progress-frame-color);
  }

  .cui-progress__fill {
    display: block;
    height: 100%;
    background-image: repeating-linear-gradient(
      90deg,
      var(--component-progress-fill-color) 0 var(--component-progress-chunk-width),
      transparent var(--component-progress-chunk-width)
        calc(var(--component-progress-chunk-width) + var(--component-progress-chunk-gap))
    );
  }

  .cui-progress[data-vertical="true"] .cui-progress__fill {
    position: absolute;
    right: 0;
    bottom: 0;
    left: 0;
    width: 100%;
    background-image: repeating-linear-gradient(
      0deg,
      var(--component-progress-fill-color) 0 var(--component-progress-chunk-width),
      transparent var(--component-progress-chunk-width)
        calc(var(--component-progress-chunk-width) + var(--component-progress-chunk-gap))
    );
  }

  .cui-progress__fill--indeterminate {
    position: absolute;
    left: 0;
    width: var(--component-progress-indeterminate-chunk-width);
    animation: cui-progress-slide var(--primitive-motion-duration-indeterminate-slide)
      var(--primitive-motion-easing-in-out-sine) infinite;
  }

  .cui-progress[data-vertical="true"] .cui-progress__fill--indeterminate {
    top: 0;
    width: 100%;
    height: var(--component-progress-indeterminate-chunk-width);
    animation-name: cui-progress-slide-vertical;
  }

  .cui-progress__value {
    position: absolute;
    top: 50%;
    right: var(--primitive-spacing-4);
    transform: translateY(-50%);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    line-height: 1;
    white-space: nowrap;
  }

  @keyframes cui-progress-slide {
    from {
      transform: translateX(0);
    }
    to {
      transform: translateX(400%);
    }
  }

  @keyframes cui-progress-slide-vertical {
    from {
      transform: translateY(0);
    }
    to {
      transform: translateY(400%);
    }
  }
</style>
