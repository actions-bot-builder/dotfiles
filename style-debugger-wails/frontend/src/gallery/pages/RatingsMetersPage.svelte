<script lang="ts">
  import { GroupBox, MediaCard, MeterBar, ScoreBadge } from "commonui-svelte";

  // Mirrors apps/style-debugger/src/tabs/ratings_meters_tab.cpp: four stacked,
  // full-width sections — score badges, formatted badges, meters, media cards.
  const badgeScores = [
    { score: 2.4, label: "2.4" },
    { score: 6.8, label: "6.8" },
    { score: 8.2, label: "8.2" },
    { score: 9.4, label: "9.4" },
    { score: 10, label: "10" },
    { score: 8.7, label: "IMDB: 8.7" },
  ];

  const formattedScores = [
    { score: 8.7, label: "IMDB: 8.7 (1M)" },
    { score: 8.2, label: "ANILIST: 8.2 S2 (4K)" },
    { score: 7.4, label: "ANILIST: 7.4 S? (1K)" },
    { score: 0, label: "IMDB: Loading…" },
  ];

  const meters = [
    { value: 0, caption: "0%" },
    { value: 35, caption: "35%" },
    { value: 100, caption: "100%" },
    { value: 82, caption: "Disk 82%", warning: true },
  ];

  const cards = [
    { title: "Example Movie A", subtitle: "Movie · 2020" },
    { title: "Example Series A", subtitle: "TV · Season 2" },
  ];
</script>

<div class="ratings">
  <GroupBox title="Score badges">
    <div class="row">
      {#each badgeScores as badge (badge.label)}
        <ScoreBadge score={badge.score} label={badge.label} />
      {/each}
    </div>
  </GroupBox>

  <GroupBox title="Formatted scores">
    <div class="row">
      {#each formattedScores as badge (badge.label)}
        <ScoreBadge score={badge.score} label={badge.label} />
      {/each}
    </div>
  </GroupBox>

  <GroupBox title="Meters">
    <div class="meters">
      {#each meters as meter (meter.caption)}
        <MeterBar
          value={meter.value}
          max={100}
          caption={meter.caption}
          fillRole={meter.warning ? "Warning" : undefined}
        />
      {/each}
    </div>
  </GroupBox>

  <GroupBox title="Media cards">
    <div class="row">
      {#each cards as card (card.title)}
        <MediaCard
          posterWidth={188}
          posterHeight={266}
          posterBg="var(--semantic-color-accent-primary)"
        >
          <span class="card-title">{card.title}</span>
          <span class="card-subtitle">{card.subtitle}</span>
        </MediaCard>
      {/each}
    </div>
  </GroupBox>
</div>

<style>
  .ratings {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-8);
    padding: var(--primitive-spacing-8);
    min-height: 100%;
  }

  /* The ratings sections start their first child at 42px from the tab edge and
     carry QGroupBox's 30px bottom inset. */
  .ratings :global(.cui-groupbox.cui-groupbox) {
    padding-top: 27px;
    padding-bottom: 30px;
  }

  .row {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    flex-wrap: wrap;
  }

  .meters {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
  }

  .card-title {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-sm);
    font-weight: var(--primitive-font-weight-semibold);
    text-align: center;
  }

  .card-subtitle {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    font-style: italic;
    text-align: center;
  }
</style>
