package omnitray

import (
	"testing"
	"time"
)

func TestNotificationActionRegistryCallbacks(t *testing.T) {
	reg := newNotificationActionRegistry()

	called := false
	reg.PutActions(42, []NotificationAction{
		{Key: "install", Label: "Install", OnClick: func() { called = true }},
		{Key: "empty_label", Label: "Ignored", OnClick: nil},
	}, time.Minute)

	cb, ok := reg.Callback(42, "install")
	if !ok {
		t.Fatal("expected callback to be registered for install action")
	}
	cb()
	if !called {
		t.Fatal("expected callback invocation to run handler")
	}

	// Secondary actions remain available on the same notification ID until expiry.
	if _, ok := reg.Callback(42, "install"); !ok {
		t.Fatal("expected callback to remain until TTL or explicit delete")
	}
	if _, ok := reg.Callback(42, "empty_label"); ok {
		t.Fatal("expected nil OnClick action not to register")
	}
	if _, ok := reg.Callback(42, "unknown"); ok {
		t.Fatal("expected unknown key not to match")
	}
}

func TestNotificationActionRegistryPutAndTakeURL(t *testing.T) {
	reg := newNotificationActionRegistry()
	reg.Put(7, "https://example.com", time.Minute)

	entry, ok := reg.Take(7)
	if !ok || entry.URL != "https://example.com" {
		t.Fatalf("Take(7) = (%+v, %v), want URL https://example.com", entry, ok)
	}
	if _, ok := reg.Take(7); ok {
		t.Fatal("expected second Take(7) to return false")
	}
}

func TestNotificationActionRegistryExpiresAfterTTL(t *testing.T) {
	reg := newNotificationActionRegistry()
	reg.PutActions(99, []NotificationAction{
		{Key: "install", Label: "Install", OnClick: func() {}},
	}, 10*time.Millisecond)

	deadline := time.Now().Add(500 * time.Millisecond)
	for time.Now().Before(deadline) {
		if _, ok := reg.Callback(99, "install"); !ok {
			return
		}
		time.Sleep(5 * time.Millisecond)
	}
	t.Fatal("expected action callback to expire after TTL")
}
