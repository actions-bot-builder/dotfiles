# Contributing

Musicplayer is a Linux Qt 6 application. It uses C++23, CMake, CommonQt,
TagLib and libmpv. See the README for standalone build requirements.

## Build and test

```sh
make build APP=musicplayer CPU=native
make test APP=musicplayer CPU=native
```

Tests run offscreen and use the test audio backend. They must not touch the real
user configuration, audio devices, network services or media library.

`cmake/sources.cmake` is generated. After adding or removing a source file, run
`python scripts/gen_sources.py` and include the updated inventory.

## Pull requests

- Keep changes focused and explain the behavior they change.
- Add a test for a regression or new behavior.
- Do not add service credentials. Integrations read user-provided values from
  the environment; tests run with those values empty.
- Run the relevant CTest suite and `python scripts/gen_sources.py --check`.

The project is licensed under GPL-3.0-or-later. Contributions are submitted
under that license.
