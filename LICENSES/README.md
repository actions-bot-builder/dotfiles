# Component licensing

This repository contains independent components with per-component licenses;
there is no umbrella license. `release-components.json` is the authoritative
license map and names the license text files that must accompany each
component. First-party build helpers, tests and documentation at the repository root
are licensed under Apache-2.0 unless a file or component declares otherwise.

- `Apache-2.0.txt` contains the Apache License, Version 2.0.
- `GPL-3.0-or-later.txt` contains the GNU General Public License, Version 3.
- `GPL-3.0-only.txt` contains the same Version 3 text for components whose
  linked dependencies do not permit later GPL versions.
- `GPL-2.0-or-later.txt` accompanies the standalone Event Calendar package,
  whose upstream metadata declares GPL-2.0-or-later.
- `everything-search` is `MIT OR Apache-2.0` and retains both project license
  texts in its directory.

Third-party code and bundled assets retain their upstream terms. Their notices
are listed in the owning component's `THIRD_PARTY_NOTICES.md` or license files.
Do not treat a component's first-party license as changing those terms.
