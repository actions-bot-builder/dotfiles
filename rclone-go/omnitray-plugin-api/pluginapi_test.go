package pluginapi

import (
	"context"
	"testing"
	"time"
)

func TestIconContributionOrdering(t *testing.T) {
	t.Parallel()
	combined := MergeIconContributions(IconPaused, IconWarning)
	if !combined.Has(IconPaused) {
		t.Error("combined contribution must include IconPaused")
	}
	if !combined.Has(IconWarning) {
		t.Error("combined contribution must include IconWarning")
	}
	if combined.HighestSeverity() != IconWarning {
		t.Errorf("expected highest severity IconWarning, got %d", combined.HighestSeverity())
	}
}

func TestIconContributionString(t *testing.T) {
	t.Parallel()
	tests := []struct {
		val  IconContribution
		want string
	}{
		{IconNormal, "Normal"},
		{IconPaused, "Paused"},
		{IconWarning, "Warning"},
		{IconError, "Error"},
		{IconPaused | IconWarning, "Paused|Warning"},
		{IconPaused | IconWarning | IconError, "Paused|Warning|Error"},
	}
	for _, tt := range tests {
		if got := tt.val.String(); got != tt.want {
			t.Errorf("%d.String() = %q, want %q", tt.val, got, tt.want)
		}
	}
}

func TestBasePluginNotifyUpdateCallsLatestCallback(t *testing.T) {
	t.Parallel()

	var calls int
	var plugin BasePlugin
	plugin.SetUpdateFunc(func() { calls++ })
	plugin.NotifyUpdate()
	plugin.ClearUpdateFunc()
	plugin.NotifyUpdate()

	if calls != 1 {
		t.Fatalf("expected exactly one callback invocation, got %d", calls)
	}
}

func TestShutdownBudgetUsesDefault(t *testing.T) {
	t.Parallel()
	if got := ShutdownBudget(nil); got != DefaultShutdownTimeout {
		t.Fatalf("ShutdownBudget(nil) = %v, want %v", got, DefaultShutdownTimeout)
	}
}

func TestShutdownBudgetUsesMaxPluginTimeout(t *testing.T) {
	t.Parallel()
	plugins := []TrayPlugin{
		stubPlugin{timeout: 5 * time.Second},
		stubPlugin{timeout: 2 * time.Minute},
	}
	if got := ShutdownBudget(plugins); got != 2*time.Minute {
		t.Fatalf("ShutdownBudget() = %v, want %v", got, 2*time.Minute)
	}
}

type stubPlugin struct {
	timeout time.Duration
}

func (stubPlugin) ID() string                                   { return "stub" }
func (stubPlugin) MenuItems() []MenuItem                        { return nil }
func (stubPlugin) IconContribution() IconContribution           { return IconNormal }
func (stubPlugin) WidgetData() WidgetData                       { return nil }
func (stubPlugin) HandleAction(context.Context, string, string) {}
func (stubPlugin) Run(_ context.Context, _ func())              {}

func (p stubPlugin) ShutdownTimeout() time.Duration { return p.timeout }
