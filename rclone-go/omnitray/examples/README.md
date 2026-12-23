# Examples

`basic` is a minimal public OmniTray application that shows the core extension points used by `mytoolbox` without depending on any private plugins.

Run it from the `omnitray` module:

```bash
go run ./examples/basic
```

The example demonstrates:

- `omnitray.NewAppBuilder(...)` composition.
- A `pluginapi.TrayPlugin` implementation with `HandleAction(ctx, action, payload)`.
- Stable menu keys and constructor options such as `pluginapi.WithKey(...)`.
- `WidgetData()` publication for external widgets.
- A cancellable action that respects the host lifecycle.