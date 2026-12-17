from __future__ import annotations

from PySide6.QtCore import (
    Qt,
)
from PySide6.QtGui import QPixmap
from PySide6.QtWidgets import (
    QHBoxLayout,
    QLabel,
    QVBoxLayout,
    QWidget,
)
from ._common import section


def build_tab(window) -> QWidget:
    from commonui_widgets import (
        ColorRole,
        ThemeTools,
        MediaCard,
        MeterBar,
        ScoreBadge,
        StyleVariant,
    )

    page = QWidget()
    layout = QVBoxLayout(page)
    layout.setContentsMargins(8, 8, 8, 8)
    layout.setSpacing(8)

    badges_body = QWidget(page)
    badges_row = QHBoxLayout(badges_body)
    for score, text in ((2.4, "2.4"), (6.8, "6.8"), (8.2, "8.2"), (9.4, "9.4"), (10.0, "10")):
        badge = ScoreBadge(badges_body)
        badge.setScore(score, text)
        badges_row.addWidget(badge, 0, Qt.AlignmentFlag.AlignVCenter)
    imdb = ScoreBadge(badges_body)
    imdb.setScore(8.7, "IMDB: 8.7")
    badges_row.addWidget(imdb, 0, Qt.AlignmentFlag.AlignVCenter)
    badges_row.addStretch(1)
    layout.addWidget(section("Score badges", badges_body))

    formatted_body = QWidget(page)
    formatted_row = QHBoxLayout(formatted_body)
    imdb_badge = ScoreBadge(formatted_body)
    imdb_badge.setScore(8.7, "IMDB: 8.7 (1M)")
    formatted_row.addWidget(imdb_badge, 0, Qt.AlignmentFlag.AlignVCenter)
    anilist_badge = ScoreBadge(formatted_body)
    anilist_badge.setScore(8.2, "ANILIST: 8.2 S2 (4K)")
    formatted_row.addWidget(anilist_badge, 0, Qt.AlignmentFlag.AlignVCenter)
    unknown_season = ScoreBadge(formatted_body)
    unknown_season.setScore(7.4, "ANILIST: 7.4 S? (1K)")
    formatted_row.addWidget(unknown_season, 0, Qt.AlignmentFlag.AlignVCenter)
    loading_badge = ScoreBadge(formatted_body)
    loading_badge.setScore(0, "IMDB: Loading…")
    formatted_row.addWidget(loading_badge, 0, Qt.AlignmentFlag.AlignVCenter)
    formatted_row.addStretch(1)
    layout.addWidget(section("Formatted scores", formatted_body))

    meters_body = QWidget(page)
    meters_column = QVBoxLayout(meters_body)
    for value, caption in ((0, "0%"), (35, "35%"), (100, "100%")):
        meter = MeterBar(meters_body)
        meter.setRange(0, 100)
        meter.setValue(value)
        meter.setCaption(caption)
        meters_column.addWidget(meter)
    warning = MeterBar(meters_body)
    warning.setRange(0, 100)
    warning.setValue(82)
    warning.setCaption("Disk 82%")
    warning.setFillRole(ColorRole.Warning)
    meters_column.addWidget(warning)
    layout.addWidget(section("Meters", meters_body))

    cards_body = QWidget(page)
    cards_row = QHBoxLayout(cards_body)
    for title, subtitle in (
        ("Example Movie A", "Movie · 2020"),
        ("Example Series A", "TV · Season 2"),
    ):
        card = MediaCard(cards_body)
        card.setFixedWidth(210)
        poster = QPixmap(188, 266)
        poster.fill(ThemeTools.themeColor(ColorRole.Accent))
        card.setPoster(poster)

        title_label = QLabel(title, card)
        title_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        ThemeTools.setStyleVariant(title_label, StyleVariant.CardTitle)
        card.contentLayout().addWidget(title_label)

        subtitle_label = QLabel(subtitle, card)
        subtitle_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        ThemeTools.setStyleVariant(subtitle_label, StyleVariant.Hint)
        card.contentLayout().addWidget(subtitle_label)

        cards_row.addWidget(card, 0, Qt.AlignmentFlag.AlignTop)
    cards_row.addStretch(1)
    layout.addWidget(section("Media cards", cards_body))

    layout.addStretch(1)
    return page
