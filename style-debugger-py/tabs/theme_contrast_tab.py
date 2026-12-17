from __future__ import annotations

from PySide6.QtCore import (
    Qt,
)
from PySide6.QtGui import (
    QColor,
)
from PySide6.QtWidgets import (
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QSlider,
    QVBoxLayout,
    QWidget,
)
import commonui


def build_tab(window) -> QWidget:
    from commonui_widgets import ScoreBadge, SmallButton, ThemeTools

    page = QWidget()
    page_layout = QVBoxLayout(page)
    page_layout.setContentsMargins(14, 14, 14, 14)
    page_layout.setSpacing(14)

    score_group = QGroupBox("Score Color Ramp && Contrast Interpolation (0.0 – 10.0)", page)
    score_layout = QVBoxLayout(score_group)
    score_row = QWidget(score_group)
    score_row_layout = QHBoxLayout(score_row)
    score_row_layout.setContentsMargins(0, 0, 0, 0)
    score_row_layout.addWidget(QLabel("Adjust Rating:", score_row))
    score = QSlider(Qt.Orientation.Horizontal)
    score.setRange(0, 100)
    score.setValue(75)
    score_row_layout.addWidget(score, 1)
    score_value = QLabel("7.5 / 10.0")
    ThemeTools.setThemedStyleSheet(
        score_value, "font-weight: bold; font-size: @font-base; min-width: 80px;"
    )
    score_row_layout.addWidget(score_value)
    # The bound ScoreBadge, so the preview is painted by the same code as the
    # C++ gallery (and recolours itself on a live theme change).
    score_badge = ScoreBadge(score_row)
    score_badge.setObjectName("scoreColorPreview")
    score_badge.setFixedSize(64, 28)
    score_row_layout.addWidget(score_badge)
    score_layout.addWidget(score_row)

    def update_score(value: int) -> None:
        rating = value / 10
        score_value.setText(f"{rating:.1f} / 10.0")
        score_badge.setScore(rating, f" ★ {rating:.1f} ")

    score.valueChanged.connect(update_score)
    update_score(score.value())
    page_layout.addWidget(score_group)

    tags_group = QGroupBox("Tag Style Semantic Hashing && Dynamic Preview", page)
    tags_layout = QVBoxLayout(tags_group)
    tag_row = QWidget()
    tag_row_layout = QHBoxLayout(tag_row)
    tag_row_layout.setContentsMargins(0, 0, 0, 0)
    tag_input = QLineEdit()
    tag_input.setObjectName("themeTagInput")
    tag_input.setPlaceholderText("Type any tag to view its deterministic palette…")
    tag_preview = QLabel(" PREVIEW ")
    tag_preview.setObjectName("dynamicTagPreview")
    tag_row_layout.addWidget(QLabel("Type Any Tag:"))
    tag_row_layout.addWidget(tag_input, 1)
    tag_row_layout.addWidget(tag_preview)
    tags_layout.addWidget(tag_row)
    samples = QWidget()
    sample_layout = QHBoxLayout(samples)
    sample_layout.setContentsMargins(0, 0, 0, 0)
    for name in ("ANIME", "MOVIE", "COMEDY", "THRILLER", "DRAMA", "SCI-FI", "URGENT", "CUSTOM"):
        chip = QLabel(name)
        apply_tag_style(chip, name, ThemeTools)
        sample_layout.addWidget(chip)
    sample_layout.addStretch(1)
    tags_layout.addWidget(samples)
    def update_tag(value: str) -> None:
        text = value.strip() or "SAMPLE"
        tag_preview.setText(f" {text.upper()} ")
        apply_tag_style(tag_preview, text, ThemeTools)

    tag_input.textChanged.connect(update_tag)
    update_tag("")
    page_layout.addWidget(tags_group)

    contrast_group = QGroupBox("WCAG 2.1 Contrast Ratio Calculator", page)
    contrast_layout = QVBoxLayout(contrast_group)
    contrast_colors = {"background": QColor(46, 125, 50), "foreground": QColor("white")}
    contrast_row = QWidget(contrast_group)
    contrast_row_layout = QHBoxLayout(contrast_row)
    contrast_row_layout.setContentsMargins(0, 0, 0, 0)
    pick_bg = SmallButton("Pick Background", contrast_row)
    pick_fg = SmallButton("Pick Foreground", contrast_row)
    sample = QLabel("WCAG Contrast Text", contrast_row)
    sample.setObjectName("wcagContrastSample")
    sample.setAlignment(Qt.AlignmentFlag.AlignCenter)
    sample.setMargin(12)
    sample.setMinimumHeight(56)
    commonui.set_text_style(
        sample,
        commonui.ColorRole.PrimaryText,
        commonui.FontScale.Base,
        True,
    )
    ratio_label = QLabel()
    ThemeTools.setThemedStyleSheet(
        ratio_label, "font-weight: bold; font-size: @font-base;"
    )
    aa_label = QLabel()
    aaa_label = QLabel()

    def contrast_badge(passed: bool) -> str:
        fill = "@success" if passed else "@danger"
        return commonui.themed_qss(
            f"background: {fill}; color: @on-accent; font-weight: bold; "
            "border-radius: @radius-xs; padding: @space-2 @space-4; font-size: 10px;"
        )

    def update_contrast() -> None:
        values = sorted(
            (
                relative_luminance(contrast_colors["background"]),
                relative_luminance(contrast_colors["foreground"]),
            ),
            reverse=True,
        )
        contrast = (values[0] + 0.05) / (values[1] + 0.05)
        commonui.instance_colors(
            sample,
            contrast_colors["background"],
            QColor(Qt.GlobalColor.transparent),
            contrast_colors["foreground"],
        )
        ratio_label.setText(f"Ratio: {contrast:.2f}:1")
        aa_label.setText(" AA PASS " if contrast >= 4.5 else " AA FAIL ")
        aaa_label.setText(" AAA PASS " if contrast >= 7 else " AAA FAIL ")
        aa_label.setStyleSheet(contrast_badge(contrast >= 4.5))
        aaa_label.setStyleSheet(contrast_badge(contrast >= 7))

    pick_bg.clicked.connect(lambda: pick_color(window, contrast_colors, update_contrast, "background", ThemeTools))
    pick_fg.clicked.connect(lambda: pick_color(window, contrast_colors, update_contrast, "foreground", ThemeTools))
    contrast_row_layout.addWidget(pick_bg)
    contrast_row_layout.addWidget(pick_fg)
    contrast_row_layout.addWidget(sample, 1)
    contrast_row_layout.addWidget(ratio_label)
    contrast_row_layout.addWidget(aa_label)
    contrast_row_layout.addWidget(aaa_label)
    contrast_row_layout.addStretch(1)
    contrast_layout.addWidget(contrast_row)
    page_layout.addWidget(contrast_group)
    update_contrast()
    page_layout.addStretch(1)
    return page


def apply_tag_style(widget: QLabel, tag: str, theme_tools) -> None:
    style = theme_tools.tagStyle(tag)
    theme_tools.setThemedStyleSheet(
        widget,
        f"background-color: {style.bg.name()}; border: 1px solid {style.border.name()}; "
        f"color: {style.text.name()}; border-radius: @radius-sm; "
        "padding: @space-4 @space-8; font-weight: bold; font-size: @font-xs;",
    )


def relative_luminance(color: QColor) -> float:
    channels = (color.redF(), color.greenF(), color.blueF())
    weights = (0.2126, 0.7152, 0.0722)
    return sum(
        weight * (channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4)
        for weight, channel in zip(weights, channels)
    )


def pick_color(window, colors: dict[str, QColor], changed, role: str, theme_tools) -> None:
    color = theme_tools.pickColor(colors[role], window, f"Pick {role.title()}")
    if color.isValid():
        colors[role] = color
        changed()
