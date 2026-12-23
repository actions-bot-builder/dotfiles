// Base plugin type and update callback contract for OmniTray plugins.

package pluginapi

import "sync/atomic"

// BasePlugin stores the host refresh callback so plugins can request tray menu
// updates without re-implementing callback plumbing. Embed this in plugin structs
// and call [BasePlugin.NotifyUpdate] to trigger a tray refresh.
type BasePlugin struct {
	update atomic.Pointer[updateCallback]
}

type updateCallback struct {
	fn func()
}

func (p *BasePlugin) SetUpdateFunc(update func()) {
	if update == nil {
		p.ClearUpdateFunc()
		return
	}
	p.update.Store(&updateCallback{fn: update})
}

func (p *BasePlugin) ClearUpdateFunc() {
	p.update.Store(nil)
}

func (p *BasePlugin) NotifyUpdate() {
	if update := p.update.Load(); update != nil && update.fn != nil {
		update.fn()
	}
}
