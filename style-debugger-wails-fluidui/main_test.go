package main

import (
	"testing"

	"github.com/wailsapp/wails/v3/pkg/fluidui/skins"
)

func TestGeneratedThemeParsesForFluidUI(t *testing.T) {
	if _, err := skins.ParseTheme("kanagawa-wave", kanagawaThemeJSON); err != nil {
		t.Fatalf("generated theme is not accepted by FluidUI: %v", err)
	}
}
