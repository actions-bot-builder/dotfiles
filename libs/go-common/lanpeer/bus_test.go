package lanpeer

import (
	"context"
	"net"
	"testing"
	"time"
)

func TestBusDeliversAUnicastMessage(t *testing.T) {
	receiver, err := Listen(0)
	if err != nil {
		t.Skip("cannot bind UDP port for test:", err)
	}
	defer func() { _ = receiver.Close() }()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	received := make(chan []byte, 1)
	done := make(chan struct{})
	go func() {
		defer close(done)
		receiver.Run(ctx, func(_ net.IP, payload []byte) {
			received <- append([]byte(nil), payload...)
		})
	}()

	sender, err := Listen(0)
	if err != nil {
		t.Fatalf("cannot bind sender: %v", err)
	}
	defer func() { _ = sender.Close() }()

	if err := sender.SendTo(net.IPv4(127, 0, 0, 1), receiver.Port(), []byte(`{"hello":"world"}`)); err != nil {
		t.Fatalf("SendTo: %v", err)
	}

	select {
	case payload := <-received:
		if want := `{"hello":"world"}`; string(payload) != want {
			t.Fatalf("payload = %q, want %q", payload, want)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for the datagram")
	}

	cancel()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Run did not return after cancellation")
	}
}

func TestCloseStopsRun(t *testing.T) {
	bus, err := Listen(0)
	if err != nil {
		t.Skip("cannot bind UDP port for test:", err)
	}
	defer func() { _ = bus.Close() }()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan struct{})
	go func() {
		defer close(done)
		bus.Run(ctx, nil)
	}()

	if err := bus.Close(); err != nil {
		t.Fatalf("Close: %v", err)
	}

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Run did not return after Close")
	}
}
