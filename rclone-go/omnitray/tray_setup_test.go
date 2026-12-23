package omnitray

import (
	"testing"

	"github.com/godbus/dbus/v5"
)

func TestIsWatcherNameChangeOnlyAcceptsWatcherSignal(t *testing.T) {
	watcher := sniWatcherService
	other := "org.kde.StatusNotifierItem-1000-1"

	tests := []struct {
		name string
		sig  *dbus.Signal
		want bool
	}{
		{
			name: "nil signal",
			sig:  nil,
			want: false,
		},
		{
			name: "unrelated signal",
			sig:  &dbus.Signal{Name: "org.freedesktop.DBus.MyNameHasAPlant", Body: []interface{}{watcher, "", ":1.5"}},
			want: false,
		},
		{
			name: "other name acquired",
			sig:  &dbus.Signal{Name: dbusNameOwnerChgSignal, Body: []interface{}{other, "", ":1.5"}},
			want: false,
		},
		{
			name: "truncated body",
			sig:  &dbus.Signal{Name: dbusNameOwnerChgSignal, Body: []interface{}{watcher}},
			want: false,
		},
		{
			name: "watcher appeared",
			sig:  &dbus.Signal{Name: dbusNameOwnerChgSignal, Body: []interface{}{watcher, "", ":1.5"}},
			want: true,
		},
		{
			name: "watcher vanished",
			sig:  &dbus.Signal{Name: dbusNameOwnerChgSignal, Body: []interface{}{watcher, ":1.5", ""}},
			want: true,
		},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			if got := isWatcherNameChange(tt.sig); got != tt.want {
				t.Errorf("isWatcherNameChange() = %v, want %v", got, tt.want)
			}
		})
	}
}

func TestDefaultSNIRulesSeedIconAndStatus(t *testing.T) {
	// The panel reads the property map at registration time, so the initial
	// icon and status must already be seeded there.
	props := defaultSNIRules("MyToolbox", "cloudstatus", sniStatusActive)
	if got := props[sniPropIconName].Value; got != "cloudstatus" {
		t.Errorf("IconName = %v, want cloudstatus", got)
	}
	if got := props[sniPropStatus].Value; got != sniStatusActive {
		t.Errorf("Status = %v, want Active", got)
	}
}

func TestDefaultSNIRulesExposeMenuAsObjectPath(t *testing.T) {
	// SNI requires the Menu property to be D-Bus type "o" (object path).
	menu, ok := defaultSNIRules("omnitray", "cloudstatus", sniStatusActive)[sniPropMenu]
	if !ok {
		t.Fatal("Menu property missing")
	}
	if _, ok := menu.Value.(dbus.ObjectPath); !ok {
		t.Errorf("Menu property is %T, want dbus.ObjectPath", menu.Value)
	}
}
