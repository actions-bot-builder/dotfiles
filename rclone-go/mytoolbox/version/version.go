package version

// Version is the mytoolbox release version from release-components.json.
var Version string

// BuildChannel is the stamped build channel (development or release).
var BuildChannel string

// GitCommit is populated via -ldflags during the build process.
var GitCommit string

// GitBranch is populated via -ldflags during the build process.
var GitBranch string
