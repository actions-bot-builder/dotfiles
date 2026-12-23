// Queries and manages systemd user services.

package utilities

import (
	"context"
	"log/slog"
	"os/exec"
	"strings"
)

type serviceManager struct{}

func newServiceManager() ServiceManager { return serviceManager{} }

func (serviceManager) IsActive(ctx context.Context, service string) bool {
	out, err := exec.CommandContext(ctx, "systemctl", "--user", "is-active", service).Output()
	return err == nil && strings.TrimSpace(string(out)) == "active"
}

func (serviceManager) Start(ctx context.Context, service string) error {
	if err := exec.CommandContext(ctx, "systemctl", "--user", "start", service).Run(); err != nil {
		slog.Error("Failed to start service", "service", service, "error", err)
		return err
	}
	slog.Info("Service started", "service", service)
	return nil
}

func (serviceManager) Stop(ctx context.Context, service string) error {
	if err := exec.CommandContext(ctx, "systemctl", "--user", "stop", service).Run(); err != nil {
		slog.Error("Failed to stop service", "service", service, "error", err)
		return err
	}
	slog.Info("Service stopped", "service", service)
	return nil
}
