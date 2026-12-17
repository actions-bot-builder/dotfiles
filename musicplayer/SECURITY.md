# Security policy

Report suspected vulnerabilities privately through the repository's GitHub
Security tab. Please do not publish exploit details in an issue.

Musicplayer reads optional service credentials from environment variables and
does not ship credentials. Reports should identify the affected version, Qt
version and desktop session, and explain what input an attacker controls.

The project depends on Qt, CommonQt, TagLib and libmpv. Vulnerabilities in
those dependencies should also be reported to their maintainers.
