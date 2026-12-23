// OmniTray plugin implementation for the Backup tool.

package backup

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

type BackupPlugin struct {
	pluginapi.BasePlugin

	cfg  *config.AppConfig
	jobs []*Job

	mu           sync.RWMutex
	notify       func(title, body string)
	lastNotified map[string]string
}

type BackupAction string

const (
	actionSyncNow         = "sync_now"
	actionSyncAll         = "sync_all"
	actionOpenDestination = "open_destination"
	widgetKeyBackupError  = "backup_error"
	backupErrorTitle      = "Backup Error"
)

// Jobs restricted to other hostnames are skipped, and the "{hostname}"
// placeholder is resolved for this machine so every host backs up to its own
// destination.
func NewBackupPlugin(cfg *config.AppConfig) *BackupPlugin {
	hostname := localHostname()
	jobs := make([]*Job, 0, len(cfg.Backup.Jobs))
	for _, jobCfg := range cfg.Backup.Jobs {
		if !jobCfg.AppliesTo(hostname) {
			slog.Debug("Backup: skipping job for another hostname",
				"job", jobCfg.Name,
				"hostnames", jobCfg.Hostnames,
				"hostname", hostname,
			)
			continue
		}
		jobs = append(jobs, NewJob(jobCfg.ForHostname(hostname)))
	}
	return &BackupPlugin{
		cfg:          cfg,
		jobs:         jobs,
		notify:       omnitray.SendNotification,
		lastNotified: make(map[string]string, len(jobs)),
	}
}

// localHostname returns this machine's hostname, which selects the backup jobs
// configured for it and fills in the "{hostname}" placeholder.
func localHostname() string {
	hostname, err := os.Hostname()
	if err != nil {
		slog.Warn("Backup: failed to read hostname", "error", err)
		return ""
	}
	return hostname
}

func (p *BackupPlugin) SetNotifyFunc(fn func(title, body string)) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.notify = fn
}

func (p *BackupPlugin) Jobs() []*Job {
	return p.jobs
}

func (p *BackupPlugin) ID() string { return "backup" }

func (p *BackupPlugin) MenuItems() []pluginapi.MenuItem {
	if !p.cfg.Backup.Enabled || len(p.jobs) == 0 {
		return nil
	}

	states := make([]JobState, 0, len(p.jobs))
	failures := 0
	var lastSync time.Time
	for _, job := range p.jobs {
		state := job.State()
		states = append(states, state)
		if state.LastError != "" {
			failures++
		}
		if state.LastSync.After(lastSync) {
			lastSync = state.LastSync
		}
	}

	title := fmt.Sprintf("●  Backup: %d file(s)", len(states))
	switch {
	case failures > 0:
		title = fmt.Sprintf("✗  Backup: %d error(s)", failures)
	case lastSync.IsZero():
		title = fmt.Sprintf("○  Backup: %d file(s)", len(states))
	default:
		title += fmt.Sprintf(" (%s)", lastSync.Local().Format(time.TimeOnly))
	}

	sub := make([]pluginapi.MenuItem, 0, len(states)+2)
	for _, state := range states {
		sub = append(sub, p.jobMenuItem(state))
	}
	sub = append(sub,
		pluginapi.Separator(),
		pluginapi.NewAction("↺  Backup All Now", true, pluginapi.PluginAction(actionSyncAll)),
	)

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("backup_root")}
}

func (p *BackupPlugin) jobMenuItem(state JobState) pluginapi.MenuItem {
	icon := "●"
	if state.LastError != "" {
		icon = "✗"
	}

	label := fmt.Sprintf("%s  %s", icon, state.Name)
	if state.LastError == "" && !state.LastSync.IsZero() {
		label += fmt.Sprintf(" (%s)", state.LastSync.Local().Format("02-01 15:04:05"))
	}

	children := []pluginapi.MenuItem{
		pluginapi.NewLabel("Source: " + state.Source),
		pluginapi.NewLabel("Destination: " + state.Destination),
		pluginapi.NewLabel("Strategy: " + string(state.Strategy)),
	}
	if state.LastError != "" {
		children = append(children, pluginapi.NewLabel("⚠  "+state.LastError))
	}
	children = append(children,
		pluginapi.Separator(),
		pluginapi.NewAction("↺  Backup Now", true, pluginapi.PluginAction(actionSyncNow, state.Name)),
		pluginapi.NewAction("📁  Open Destination", true, pluginapi.PluginAction(actionOpenDestination, state.Name)),
	)

	return pluginapi.NewSubMenu(label, children).WithKey("backup_job_" + menuKey(state.Name))
}

func (p *BackupPlugin) IconContribution() pluginapi.IconContribution {
	if !p.cfg.Backup.Enabled {
		return pluginapi.IconNormal
	}
	for _, job := range p.jobs {
		if job.State().LastError != "" {
			return pluginapi.IconError
		}
	}
	return pluginapi.IconNormal
}

func (p *BackupPlugin) WidgetData() pluginapi.WidgetData {
	if !p.cfg.Backup.Enabled {
		return nil
	}
	for _, job := range p.jobs {
		if lastError := job.State().LastError; lastError != "" {
			return pluginapi.WidgetData{widgetKeyBackupError: lastError}
		}
	}
	return nil
}

func (p *BackupPlugin) HandleAction(ctx context.Context, action string, payload string) {
	switch BackupAction(action) {
	case actionSyncNow:
		job := p.jobByName(payload)
		if job == nil {
			slog.Warn("Backup: unknown job for action", "action", action, "job", payload)
			return
		}
		go p.syncJob(ctx, job)
	case actionSyncAll:
		for _, job := range p.jobs {
			go p.syncJob(ctx, job)
		}
	case actionOpenDestination:
		job := p.jobByName(payload)
		if job == nil {
			slog.Warn("Backup: unknown job for action", "action", action, "job", payload)
			return
		}
		if err := omnitray.OpenPath(filepath.Dir(job.Config().Destination)); err != nil {
			slog.Warn("Backup: failed to open destination folder", "job", job.Config().Name, "error", err)
		}
	}
}

// missingSourceJobs returns the jobs whose configured source is absent on this
// host.
func (p *BackupPlugin) missingSourceJobs() []*Job {
	missing := make([]*Job, 0, len(p.jobs))
	for _, job := range p.jobs {
		if _, err := os.Stat(job.Config().Source); errors.Is(err, os.ErrNotExist) {
			missing = append(missing, job)
		}
	}
	return missing
}

func (p *BackupPlugin) Run(ctx context.Context, update func()) {
	if !p.cfg.Backup.Enabled || len(p.jobs) == 0 {
		<-ctx.Done()
		return
	}

	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	for _, job := range p.missingSourceJobs() {
		slog.Warn("Backup: configured source is missing on this host; the job cannot back up until it exists",
			"job", job.Config().Name,
			"source", job.Config().Source,
		)
	}

	var wg sync.WaitGroup
	for _, job := range p.jobs {
		wg.Add(1)
		go func(job *Job) {
			defer wg.Done()
			p.runJob(ctx, job)
		}(job)
	}
	wg.Wait()
}

func (p *BackupPlugin) ShutdownTimeout() time.Duration { return 5 * time.Second }

// runJob surfaces a watch failure (such as a missing source) on the job instead
// of silently disabling the backup.
func (p *BackupPlugin) runJob(ctx context.Context, job *Job) {
	p.syncJob(ctx, job)

	if err := job.Watch(ctx, func(ctx context.Context) { p.syncJob(ctx, job) }); err != nil {
		if ctx.Err() != nil {
			return
		}
		job.setError(err)
		slog.Error("Backup: stopped watching source", "job", job.Config().Name, "error", err)
		p.notifyError(job, err)
		p.NotifyUpdate()
	}
}

func (p *BackupPlugin) syncJob(ctx context.Context, job *Job) {
	copied, err := job.Sync(ctx)
	if err != nil {
		p.notifyError(job, err)
	} else if copied {
		p.clearNotification(job)
	}
	p.NotifyUpdate()
}

func (p *BackupPlugin) jobByName(name string) *Job {
	for _, job := range p.jobs {
		if job.Config().Name == name {
			return job
		}
	}
	return nil
}

// notifyError notifies once per distinct error so a repeatedly failing job does
// not spam the desktop.
func (p *BackupPlugin) notifyError(job *Job, err error) {
	name := job.Config().Name
	message := err.Error()

	p.mu.Lock()
	if p.lastNotified[name] == message {
		p.mu.Unlock()
		return
	}
	p.lastNotified[name] = message
	notify := p.notify
	p.mu.Unlock()

	if notify != nil {
		notify(backupErrorTitle, fmt.Sprintf("%s: %s", name, message))
	}
}

func (p *BackupPlugin) clearNotification(job *Job) {
	p.mu.Lock()
	defer p.mu.Unlock()
	delete(p.lastNotified, job.Config().Name)
}

// menuKey turns a job name into a stable reconciliation key.
func menuKey(name string) string {
	return strings.Map(func(r rune) rune {
		switch {
		case r >= 'a' && r <= 'z', r >= 'A' && r <= 'Z', r >= '0' && r <= '9', r == '-', r == '_':
			return r
		default:
			return '_'
		}
	}, name)
}
