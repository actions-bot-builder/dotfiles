// OmniTray plugin exposing the LAN media server.

package mediaserver

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"os"
	"os/exec"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

const (
	pluginID         = "media_server"
	actionToggle     = "toggle"
	actionCopyURL    = "copy_url"
	actionAddFolder  = "add_folder"
	actionRemovePref = "remove_folder:"
)

// Plugin serves local TV shows over LAN HTTP for iOS 10 Safari using RAM-only
// HLS transcoding. It starts disabled by default and allocates no server,
// goroutines, or /dev/shm workspace until explicitly enabled in the tray menu.
type Plugin struct {
	pluginapi.BasePlugin

	mu      sync.Mutex
	enabled bool
	server  *mediaServer

	localIPFn    func() string
	pickFolderFn func(context.Context, string) (string, error)
	notifyFn     func(title, body string, isError bool)
}

func NewPlugin() *Plugin {
	return &Plugin{
		localIPFn:    detectLocalLANIP,
		pickFolderFn: kdialogPickDirectory,
		notifyFn: func(title, body string, isError bool) {
			urgency, timeout := notificationParams(isError)
			omnitray.SendNotificationCustom(title, body, urgency, timeout)
		},
	}
}

func notificationParams(isError bool) (byte, time.Duration) {
	if isError {
		return 2, 0
	}
	return 0, 5 * time.Second
}

func (p *Plugin) notify(title, body string, isError bool) {
	if p.notifyFn != nil {
		p.notifyFn(title, body, isError)
	}
}

func (p *Plugin) ID() string { return pluginID }

func (p *Plugin) IconContribution() pluginapi.IconContribution { return pluginapi.IconNormal }

func (p *Plugin) WidgetData() pluginapi.WidgetData { return nil }

func (p *Plugin) ShutdownTimeout() time.Duration { return 5 * time.Second }

func (p *Plugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()
	<-ctx.Done()
	p.stopServer()
}

func (p *Plugin) MenuItems() []pluginapi.MenuItem {
	p.mu.Lock()
	enabled := p.enabled
	port := defaultPort
	if p.server != nil {
		port = p.server.port
	}
	p.mu.Unlock()

	ip := p.localIP()
	if !enabled {
		if cfg, err := LoadServerConfig(); err == nil && cfg.Port > 0 {
			port = cfg.Port
		}
	}
	url := fmt.Sprintf("http://%s:%d", ip, port)

	rootLabel := "Media Server [Disabled]"
	toggleLabel := "▶  Enable"
	toggleIcon := "media-playback-start-symbolic"
	if enabled {
		rootLabel = fmt.Sprintf("Media Server [%s:%d]", ip, port)
		toggleLabel = "⏹  Disable"
		toggleIcon = "media-playback-stop-symbolic"
	}

	children := []pluginapi.MenuItem{
		pluginapi.NewAction(
			toggleLabel,
			true,
			pluginapi.PluginAction(actionToggle),
			pluginapi.WithKey("toggle"),
			pluginapi.WithIcon(toggleIcon),
		),
		pluginapi.NewAction(
			fmt.Sprintf("Local IP: %s", ip),
			true,
			pluginapi.PluginAction(actionCopyURL, url),
			pluginapi.WithKey("local_ip"),
			pluginapi.WithIcon("network-wired-symbolic"),
		),
	}
	if enabled {
		children = append(children, pluginapi.NewAction(
			"Open "+url,
			true,
			pluginapi.OpenURL(url),
			pluginapi.WithKey("open_url"),
			pluginapi.WithIcon("internet-web-browser"),
		))
	}

	children = append(children,
		pluginapi.Separator(),
		pluginapi.NewAction(
			"Add Media Folder...",
			true,
			pluginapi.PluginAction(actionAddFolder),
			pluginapi.WithKey("add_folder"),
			pluginapi.WithIcon("folder-add-symbolic"),
		),
	)

	if cfg, err := LoadServerConfig(); err == nil && len(cfg.ExtraFolders) > 0 {
		removeChildren := make([]pluginapi.MenuItem, 0, len(cfg.ExtraFolders))
		for _, folder := range cfg.ExtraFolders {
			removeChildren = append(removeChildren, pluginapi.NewAction(
				"✕  "+folder,
				true,
				pluginapi.PluginAction(actionRemovePref+folder),
				pluginapi.WithKey("rm:"+folder),
				pluginapi.WithIcon("list-remove-symbolic"),
			))
		}
		children = append(children, pluginapi.NewSubMenu(
			fmt.Sprintf("Extra Folders (%d)", len(cfg.ExtraFolders)),
			removeChildren,
			pluginapi.WithKey("extra_folders"),
			pluginapi.WithIcon("folder-symbolic"),
		))
	}

	return []pluginapi.MenuItem{
		pluginapi.NewSubMenu(
			rootLabel,
			children,
			pluginapi.WithKey("media_server_root"),
			pluginapi.WithIcon("video-television"),
		),
	}
}

func (p *Plugin) HandleAction(ctx context.Context, action string, payload string) {
	switch {
	case action == actionToggle:
		p.toggleServer(ctx)
	case action == actionCopyURL:
		target := strings.TrimSpace(payload)
		if target == "" {
			target = p.localIP()
		}
		if err := omnitray.CopyToClipboard(ctx, target); err != nil {
			p.notify("Media Server", "Failed to copy URL: "+err.Error(), true)
		} else {
			p.notify("Media Server", "Copied to clipboard: "+target, false)
		}
	case action == actionAddFolder:
		p.handleAddFolder(ctx)
	case strings.HasPrefix(action, actionRemovePref):
		folder := strings.TrimPrefix(action, actionRemovePref)
		if _, removed, err := RemoveExtraFolder(folder); err != nil {
			p.notify("Media Server", "Failed to remove folder: "+err.Error(), true)
		} else if removed {
			p.notify("Media Server", "Removed extra folder: "+folder, false)
			p.NotifyUpdate()
		}
	}
}

func (p *Plugin) toggleServer(ctx context.Context) {
	p.mu.Lock()
	currentlyEnabled := p.enabled
	p.mu.Unlock()

	if currentlyEnabled {
		p.stopServer()
		p.NotifyUpdate()
		return
	}

	cfg, err := LoadServerConfig()
	port := defaultPort
	if err == nil && cfg.Port > 0 {
		port = cfg.Port
	}
	srv, err := startMediaServer(ctx, port)
	if err != nil {
		slog.Error("mediaserver: failed to start", "error", err)
		p.notify("Media Server", "Failed to start: "+err.Error(), true)
		return
	}

	p.mu.Lock()
	if p.enabled {
		p.mu.Unlock()
		srv.stop()
		return
	}
	p.server = srv
	p.enabled = true
	boundPort := srv.port
	p.mu.Unlock()

	url := fmt.Sprintf("http://%s:%d", p.localIP(), boundPort)
	p.notify("Media Server Started", "Open in iPad Safari: "+url, false)
	p.NotifyUpdate()
}

func (p *Plugin) stopServer() {
	p.mu.Lock()
	srv := p.server
	p.server = nil
	p.enabled = false
	p.mu.Unlock()
	if srv != nil {
		srv.stop()
	}
}

func (p *Plugin) handleAddFolder(ctx context.Context) {
	home, err := os.UserHomeDir()
	if err != nil {
		home = os.Getenv("HOME")
	}
	picker := p.pickFolderFn
	if picker == nil {
		picker = kdialogPickDirectory
	}
	selected, err := picker(ctx, home)
	if err != nil {
		slog.Warn("mediaserver: directory picker failed", "error", err)
		p.notify("Media Server", "Folder picker failed: "+err.Error(), true)
		return
	}
	selected = strings.TrimSpace(selected)
	if selected == "" {
		return
	}
	_, added, err := AddExtraFolder(selected)
	if err != nil {
		p.notify("Media Server", "Failed to add folder: "+err.Error(), true)
		return
	}
	if added {
		p.notify("Media Server", "Added folder: "+selected, false)
		p.NotifyUpdate()
	} else {
		p.notify("Media Server", "Folder already configured: "+selected, false)
	}
}

func (p *Plugin) localIP() string {
	if p.localIPFn != nil {
		if ip := strings.TrimSpace(p.localIPFn()); ip != "" {
			return ip
		}
	}
	return "127.0.0.1"
}

func kdialogPickDirectory(ctx context.Context, startDir string) (string, error) {
	if _, err := exec.LookPath("kdialog"); err != nil {
		return "", fmt.Errorf("kdialog is not installed")
	}
	cmd := exec.CommandContext(ctx, "kdialog", "--getexistingdirectory", startDir, "--title", "Add Media Folder")
	out, err := cmd.Output()
	if err != nil {
		var exitErr *exec.ExitError
		if errors.As(err, &exitErr) && exitErr.ExitCode() == 1 {
			return "", nil
		}
		return "", err
	}
	return strings.TrimSpace(string(out)), nil
}

func detectLocalLANIP() string {
	// A UDP "dial" sends no packets and completes immediately, so there is no
	// caller-scoped lifetime to cancel; MenuItems also probes this without a
	// request context.
	conn, err := (&net.Dialer{}).DialContext(context.Background(), "udp4", "1.1.1.1:80")
	if err == nil {
		defer func() { _ = conn.Close() }()
		if udpAddr, ok := conn.LocalAddr().(*net.UDPAddr); ok && udpAddr.IP != nil && !udpAddr.IP.IsLoopback() {
			return udpAddr.IP.String()
		}
	}
	ifaces, err := net.Interfaces()
	if err == nil {
		for _, iface := range ifaces {
			if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagLoopback != 0 {
				continue
			}
			addrs, err := iface.Addrs()
			if err != nil {
				continue
			}
			for _, addr := range addrs {
				var ip net.IP
				switch v := addr.(type) {
				case *net.IPNet:
					ip = v.IP
				case *net.IPAddr:
					ip = v.IP
				}
				if ip4 := ip.To4(); ip4 != nil && !ip4.IsLoopback() {
					return ip4.String()
				}
			}
		}
	}
	return "127.0.0.1"
}
