// Package lanpeer carries messages between the machines on one LAN.
//
// Every peer binds the same UDP port and broadcasts to the link's broadcast
// addresses, so a message needs no discovery step and no server. Package
// lanaddr resolves those addresses; this one owns the socket, the read loop and
// the sends. The payload format belongs to the caller.
package lanpeer

import (
	"context"
	"errors"
	"net"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/lanaddr"
)

// readBufferSize fits every message the tray app, the watchlist election and the
// media discovery exchange. A larger datagram is truncated and fails to decode,
// so the caller drops it like any other malformed message.
const readBufferSize = 4096

// Bus is the UDP socket shared by the peers of one broadcast domain.
type Bus struct {
	conn *net.UDPConn
	port int
}

// Listen binds port on every interface; port 0 binds an ephemeral one.
func Listen(port int) (*Bus, error) {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4zero, Port: port})
	if err != nil {
		return nil, err
	}

	return &Bus{conn: conn, port: conn.LocalAddr().(*net.UDPAddr).Port}, nil
}

// Port is the bound port, which differs from the requested one for an ephemeral
// bind.
func (b *Bus) Port() int {
	return b.port
}

// Run reads datagrams until ctx is cancelled or the bus is closed, handing each
// payload to handle with the sender's address. The payload aliases the read
// buffer, so handle must decode it before it returns.
func (b *Bus) Run(ctx context.Context, handle func(from net.IP, payload []byte)) {
	go func() {
		<-ctx.Done()
		_ = b.conn.Close()
	}()

	buffer := make([]byte, readBufferSize)
	for {
		n, addr, err := b.conn.ReadFromUDP(buffer)
		if err != nil {
			if ctx.Err() != nil || errors.Is(err, net.ErrClosed) {
				return
			}
			continue
		}
		if handle != nil {
			handle(addr.IP, buffer[:n])
		}
	}
}

// Close releases the socket. Run also closes it when ctx is cancelled.
func (b *Bus) Close() error {
	return b.conn.Close()
}

// Broadcast sends payload to port on every LAN broadcast address. One
// unreachable target must not keep the others from hearing the message, so the
// returned error joins the failures.
func (b *Bus) Broadcast(payload []byte) error {
	var failures []error
	for _, target := range lanaddr.BroadcastTargets() {
		conn, err := net.DialUDP("udp", nil, &net.UDPAddr{IP: net.ParseIP(target), Port: b.port})
		if err != nil {
			failures = append(failures, err)
			continue
		}
		if _, err := conn.Write(payload); err != nil {
			failures = append(failures, err)
		}
		_ = conn.Close()
	}

	return errors.Join(failures...)
}

// SendTo sends payload to one peer. Commands use it so they reach only the
// machine they were requested for.
func (b *Bus) SendTo(ip net.IP, port int, payload []byte) error {
	conn, err := net.DialUDP("udp", nil, &net.UDPAddr{IP: ip, Port: port})
	if err != nil {
		return err
	}
	_, err = conn.Write(payload)
	_ = conn.Close()

	return err
}
