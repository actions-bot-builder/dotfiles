# Event Calendar

This is a local Plasma 6 fork of [Zren's original Event Calendar](https://github.com/Zren/plasma-applet-eventcalendar), based on the maintained [ALikesToCode fork](https://github.com/ALikesToCode/plasma-applet-eventcalendar) at commit `d6d55cb53aee847b731807ef06a94d1e6c006b9f`.

Install the checkout package with `make install-plasmoids` from the repository
root. The package uses its own ID, `org.kde.plasma.eventcalendarfork`, so it can
coexist with another Event Calendar installation. The package imports its
controls and design tokens from the shared `CommonUi` module. A checkout
resolves the module through the `plasmoids/common-ui` link. Downloaded app
releases use the `commonui-sdk` package installed by the CommonUI installer.
Older release bundles may include their own module while they are upgraded.

Runtime requirements are Plasma 6, Python 3, and a Secret Service or KWallet
implementation for Google credentials. iCalendar import additionally needs
`icalendar` and `recurring-ical-events`; local PIM events need the Akonadi
Plasma calendar plugin. Install the two Python iCalendar dependencies for the
regression tests with:

```sh
python3 -m pip install -r plasmoids/org.kde.plasma.eventcalendarfork/requirements-test.txt
```

The root `make test-eventcalendar` target checks both imports first. On Arch or
CachyOS, it installs missing system dependencies with `sudo pacman`:
`python-icalendar` and `python-recurring-ical-events`. For a virtual environment
or another distribution, install the requirements file into the interpreter
selected by `EVENTCALENDAR_PYTHON`.

The `contents/scripts/` files document the runtime feature dependencies.

The upstream package metadata declares `GPL-2.0-or-later`. The license text is
in [`LICENSES/GPL-2.0-or-later.txt`](../../LICENSES/GPL-2.0-or-later.txt).
