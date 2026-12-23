# Plugin Guide

## Plugin Contract
Implement `pluginapi.TrayPlugin`:
```go
type TrayPlugin interface {
    ID() string
    MenuItems() []MenuItem
    IconContribution() IconContribution
    WidgetData() WidgetData
    HandleAction(ctx context.Context, action string, payload string)
    Run(ctx context.Context, update func())
    ShutdownTimeout() time.Duration
}
```
`Run` executes in its own goroutine; invoke `update` on state changes.

## Menu Design & Actions
- Use `pluginapi` constructors (`NewAction`, `NewLabel`, `NewSubMenu`, `Separator`).
- Attach stable keys via `WithKey(...)` on dynamic menus to prevent submenu collapse during VDOM reconciliation.
- Define action constants in the plugin package and route clicks with `PluginAction(verb, payload)`.
- `HandleAction` should validate inputs, treat invalid actions as no-ops, and honor `ctx`.

## Execution & Persistence
- Keep background tasks in `Run` and propagate `ctx` to subprocesses, HTTP requests, and timers.
- Set `ShutdownTimeout` to cover worst-case graceful drain time.
- Follow XDG directories; store volatile runtime flags in RAM (`/dev/shm`).
- Isolate OS differences behind build tags rather than runtime checks.
- Test state transitions with deterministic polling (`require.Eventually`), not arbitrary sleeps.
