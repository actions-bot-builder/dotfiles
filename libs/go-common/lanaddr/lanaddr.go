// Package lanaddr resolves the UDP broadcast targets used by LAN discovery.
package lanaddr

import (
	"net"
	"slices"
	"sync"
	"time"
)

const (
	// limitedBroadcast reaches every interface on the local link.
	limitedBroadcast = "255.255.255.255"

	// refresh bounds how stale a cached interface list can get. (a VPN or Wi-Fi switch)
	refresh = 2 * time.Minute
	// retry is used after a failed enumeration so a transient netlink error
	// does not freeze discovery for a full refresh interval.
	retry = 10 * time.Second
)

var (
	mu       sync.Mutex
	cached   []string
	nextScan time.Time
)

func BroadcastTargets() []string {
	mu.Lock()
	defer mu.Unlock()

	now := time.Now()
	if len(cached) > 0 && now.Before(nextScan) {
		return cached
	}

	targets, err := enumerate()
	if err != nil {
		// Keep the last good list: losing netlink access for a moment must not
		// drop broadcasts to interfaces we already know about.
		if len(cached) > 0 {
			nextScan = now.Add(retry)
			return cached
		}
		cached = []string{limitedBroadcast}
		nextScan = now.Add(retry)
		return cached
	}

	cached = targets
	nextScan = now.Add(refresh)
	return cached
}

func enumerate() ([]string, error) {
	ifaces, err := net.Interfaces()
	if err != nil {
		return nil, err
	}

	targets := []string{limitedBroadcast}
	for _, iface := range ifaces {
		if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagBroadcast == 0 {
			continue
		}
		addrs, err := iface.Addrs()
		if err != nil {
			continue
		}
		for _, addr := range addrs {
			ipNet, ok := addr.(*net.IPNet)
			if !ok || ipNet.IP.To4() == nil || len(ipNet.Mask) != 4 {
				continue
			}
			ip := ipNet.IP.To4()
			mask := ipNet.Mask
			broadcast := net.IPv4(
				ip[0]|^mask[0],
				ip[1]|^mask[1],
				ip[2]|^mask[2],
				ip[3]|^mask[3],
			)
			if !slices.Contains(targets, broadcast.String()) {
				targets = append(targets, broadcast.String())
			}
		}
	}
	return targets, nil
}
