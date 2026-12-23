# Security policy

## Supported versions

`0.0.x` is the only line. There are no long-term branches: a fix lands on `main`
and is released as the next `v0.0.<n>`.

## Reporting a vulnerability

Use GitHub's **private vulnerability reporting** (the repository's *Security* tab
→ *Report a vulnerability*). Please do not open a public issue for a suspected
vulnerability, and do not include exploit details in a pull request.

A useful report says what the attacker controls, what they gain, and the versions
and desktop session (Wayland/X11, Qt version) it was reproduced on. You can
expect an acknowledgement within a few days; a fix ships in the next release and
the advisory is published with it.

## Scope

In scope: the C++ library, the Qt style plugin, the PySide6 extension and the
packaging (`CMakeLists.txt`, `pyproject.toml`, the CI image).

Report bugs in Qt, PySide6, KF6, the desktop, or preview tools upstream. Report
CommonUI's handling of untrusted input or its invocation of preview tools here.

## Notes for consumers

- Optional integrations launch external programs for operations such as
  document previews and opening the file manager.
- The style plugin is loaded by Qt from the plugin directory; installing it
  system-wide is equivalent to trusting this build.
- Snapshots and test fixtures contain no real user data.
