// Server-sent-event hub for revision broadcasts.

package watchlist

type EventHub struct {
	mu          watchlistMutex
	subscribers map[chan struct{}]struct{}
}

func NewEventHub() *EventHub {
	return &EventHub{subscribers: make(map[chan struct{}]struct{})}
}

var GlobalHub = NewEventHub()

func (hub *EventHub) Subscribe() chan struct{} {
	hub.mu.Lock()
	defer hub.mu.Unlock()
	channel := make(chan struct{}, 1)
	hub.subscribers[channel] = struct{}{}
	return channel
}

func (hub *EventHub) Unsubscribe(channel chan struct{}) {
	hub.mu.Lock()
	defer hub.mu.Unlock()
	if _, exists := hub.subscribers[channel]; !exists {
		return
	}
	delete(hub.subscribers, channel)
	close(channel)
}

// Broadcast is a coalesced change notification. Subscribers read the current
// revision after waking, so delayed publishers cannot send stale revisions.
func (hub *EventHub) Broadcast() {
	hub.mu.Lock()
	defer hub.mu.Unlock()
	for channel := range hub.subscribers {
		select {
		case channel <- struct{}{}:
		default:
			select {
			case <-channel:
			default:
			}
			channel <- struct{}{}
		}
	}
}
