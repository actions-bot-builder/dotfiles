package theme

import (
	"image/color"
	"math"
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
)

func TestDarkerLighterAndPressedShade(t *testing.T) {
	if got := ToHex(Darker(color.NRGBA{R: 255, A: 255}, 2)); got != "#800000" {
		t.Fatalf("Darker red = %s, want #800000", got)
	}
	if got := ToHex(Darker(tokens.ColorAccentPrimary, 1)); got != tokens.ColorAccentPrimaryHex {
		t.Fatalf("Darker identity = %s, want %s", got, tokens.ColorAccentPrimaryHex)
	}
	if got := ToHex(Lighter(color.NRGBA{R: 128, G: 128, B: 128, A: 255}, 2)); got != "#ffffff" {
		t.Fatalf("Lighter grey = %s, want #ffffff", got)
	}
	shaded := PressedShade(tokens.ColorAccentSuccess)
	if shaded != Darker(tokens.ColorAccentSuccess, 1.15) {
		t.Fatalf("PressedShade mismatch: %v", shaded)
	}
	if shaded == tokens.ColorAccentSuccess {
		t.Fatal("PressedShade did not darken success accent")
	}
}

func TestMixAndContrast(t *testing.T) {
	if got := ToHex(Mix(color.NRGBA{A: 255}, color.NRGBA{R: 255, G: 255, B: 255, A: 255}, 0.5)); got != "#808080" {
		t.Fatalf("Mix 0.5 = %s, want #808080", got)
	}
	ratio := ContrastRatio(color.NRGBA{A: 255}, color.NRGBA{R: 255, G: 255, B: 255, A: 255})
	if math.Abs(ratio-21.0) > 0.01 {
		t.Fatalf("black/white ratio = %.2f, want 21", ratio)
	}
	for _, fill := range []color.NRGBA{
		tokens.ColorAccentPrimary,
		tokens.ColorAccentSuccess,
		tokens.ColorAccentWarning,
		tokens.ColorSurfaceButton,
	} {
		ink := ContrastTextColor(fill, tokens.ColorTextPrimary, tokens.ColorTextOnAccent)
		if ContrastRatio(fill, ink) < 4.5 {
			t.Fatalf("contrast for %s with chosen ink %s below AA", ToHex(fill), ToHex(ink))
		}
	}
}

func TestGetTagStyleDeterministicCaseInsensitive(t *testing.T) {
	a := GetTagStyle("  ambient ", nil)
	b := GetTagStyle("AMBIENT", nil)
	if a != b {
		t.Fatalf("tag style differed on whitespace/case: %+v vs %+v", a, b)
	}
	if GetTagStyle("ANIME", nil).Bg == GetTagStyle("MOVIE", nil).Bg {
		t.Fatal("expected distinct hashes for ANIME and MOVIE")
	}
}

func TestScoreBandsAndFormatting(t *testing.T) {
	if got := ScoreFill(0, nil, tokens.ColorSurfaceElevated); got != tokens.ColorSurfaceElevated {
		t.Fatalf("score 0 fill = %v, want elevated", got)
	}
	if got := ScoreFill(7.5, nil, tokens.ColorSurfaceElevated); got != tokens.ColorAccentOrange {
		t.Fatalf("score 7.5 fill = %v, want orange", got)
	}
	if got := ScoreFill(8.2, nil, tokens.ColorSurfaceElevated); got != tokens.ColorScoreHigh {
		t.Fatalf("score 8.2 fill = %v, want high", got)
	}
	if got := ScoreFill(9.4, nil, tokens.ColorSurfaceElevated); got != tokens.ColorScoreExcellent {
		t.Fatalf("score 9.4 fill = %v, want excellent", got)
	}
	if got := ScoreFill(10.0, nil, tokens.ColorSurfaceElevated); got != tokens.ColorScoreExceptional {
		t.Fatalf("score 10 fill = %v, want exceptional", got)
	}
	if got := ScoreInk(9.5, nil); got != tokens.ColorScoreExcellentInk {
		t.Fatalf("score 9.5 ink = %v, want excellent ink", got)
	}
	if got := FormatScore(7.25); got != "7.3 / 10.0" {
		t.Fatalf("FormatScore(7.25) = %q, want 7.3 / 10.0", got)
	}
}
