<script lang="ts">
  import { ChevronDown, ChevronLeft, ChevronRight } from "@lucide/svelte";

  type Props = {
    year?: number;
    month?: number;
    day?: number;
    onSelect?: (date: { year: number; month: number; day: number }) => void;
    class?: string;
  };

  let {
    year = $bindable(2025),
    month = $bindable(11),
    day = $bindable(19),
    onSelect,
    class: className = "",
  }: Props = $props();

  const MONTH_NAMES = [
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December",
  ];
  const WEEKDAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"];

  const gridDays = $derived.by(() => {
    const first = new Date(year, month - 1, 1);
    const startOffset = (first.getDay() + 6) % 7;
    const daysInMonth = new Date(year, month, 0).getDate();
    const prevMonthDays = new Date(year, month - 1, 0).getDate();
    const cells: { day: number; inMonth: boolean }[] = [];

    for (let i = startOffset - 1; i >= 0; i--) {
      cells.push({ day: prevMonthDays - i, inMonth: false });
    }
    for (let d = 1; d <= daysInMonth; d++) {
      cells.push({ day: d, inMonth: true });
    }
    while (cells.length < 42) {
      cells.push({ day: cells.length - startOffset - daysInMonth + 1, inMonth: false });
    }
    return cells;
  });

  function shiftMonth(delta: number) {
    let m = month + delta;
    let y = year;
    if (m < 1) {
      m = 12;
      y -= 1;
    } else if (m > 12) {
      m = 1;
      y += 1;
    }
    month = m;
    year = y;
  }
</script>

<!-- QCalendarWidget with the shared day-cell painter: a bordered surface, a
     32px navigation row and one hairline between every cell. -->
<div class="cui-calendar {className}" data-cui-component="CalendarWidget">
  <div class="cui-cal-nav">
    <button type="button" class="cui-cal-nav-btn" aria-label="Previous month" onclick={() => shiftMonth(-1)}>
      <ChevronLeft size={14} />
    </button>
    <div class="cui-cal-title">
      <span>{MONTH_NAMES[month - 1]}</span>
      <ChevronDown class="cui-cal-title-chevron" size={10} stroke-width={1.6} />
      <span>{year}</span>
    </div>
    <button type="button" class="cui-cal-nav-btn" aria-label="Next month" onclick={() => shiftMonth(1)}>
      <ChevronRight size={14} />
    </button>
  </div>

  <div class="cui-cal-grid">
    {#each WEEKDAYS as wd (wd)}
      <div class="cui-cal-weekday">{wd}</div>
    {/each}
    {#each gridDays as cell, idx (idx)}
      {@const selected = cell.inMonth && cell.day === day}
      <button
        type="button"
        class="cui-cal-cell"
        data-in-month={cell.inMonth}
        data-selected={selected}
        onclick={() => {
          if (!cell.inMonth) return;
          day = cell.day;
          onSelect?.({ year, month, day });
        }}
      >
        {cell.day}
      </button>
    {/each}
  </div>
</div>

<style>
  .cui-calendar {
    width: 100%;
    display: flex;
    flex-direction: column;
    overflow: hidden;
    border: var(--component-calendar-grid-width) solid
      var(--component-calendar-border-color);
    border-radius: var(--primitive-radius-base);
    background: var(--component-calendar-surface);
    /* QCalendarWidget leaves an 8px inset below the last week row. */
    padding-bottom: var(--primitive-spacing-8);
  }

  .cui-cal-nav {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex: 0 0 auto;
    height: var(--component-calendar-header-height);
    padding-inline: var(--primitive-spacing-8);
  }

  .cui-cal-nav-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: var(--component-calendar-nav-width);
    height: calc(var(--component-calendar-header-height) - var(--primitive-spacing-8));
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-accent);
  }

  .cui-cal-nav-btn:hover {
    background: var(--semantic-color-surface-selection);
  }

  .cui-cal-title {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-sm);
    font-weight: var(--primitive-font-weight-bold);
  }

  .cui-cal-title-chevron {
    color: var(--semantic-color-text-secondary);
  }

  .cui-cal-grid {
    display: grid;
    grid-template-columns: repeat(7, minmax(0, 1fr));
  }

  .cui-cal-weekday,
  .cui-cal-cell {
    display: flex;
    align-items: center;
    justify-content: center;
    /* The cell token is the inner box; the hairline adds the 25px Qt pitch. */
    height: calc(
      var(--component-calendar-cell-height) + var(--component-calendar-grid-width)
    );
    box-shadow:
      inset calc(-1 * var(--component-calendar-grid-width)) 0 0
        var(--component-calendar-grid-color),
      inset 0 calc(-1 * var(--component-calendar-grid-width)) 0
        var(--component-calendar-grid-color);
  }

  .cui-cal-weekday {
    /* Qt's weekday header is two pixels taller than a day cell. */
    height: calc(
      var(--component-calendar-cell-height) + var(--component-calendar-grid-width) + 2px
    );
    color: var(--component-calendar-weekday-color);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-cal-cell {
    position: relative;
    border: 0;
    border-radius: 0;
    padding: var(--primitive-spacing-2);
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    text-align: center;
  }

  .cui-cal-cell[data-in-month="false"] {
    color: var(--semantic-color-text-dim);
  }

  .cui-cal-cell[data-in-month="true"]:hover:not([data-selected="true"]) {
    background: var(--semantic-color-surface-row-hover);
    background-clip: content-box;
  }

  .cui-cal-cell[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
    background-clip: content-box;
    border-radius: var(--primitive-radius-sm);
    font-weight: var(--primitive-font-weight-bold);
  }
</style>
