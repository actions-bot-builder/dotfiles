package version

// Version is the watchlistd release version from release-components.json.
var Version string

// BuildChannel is the stamped build channel (development or release).
var BuildChannel string

// GitCommit is populated via -ldflags during the build process.
var GitCommit string

// GitBranch is populated via -ldflags during the build process.
var GitBranch string

// ContractRevision is stamped via -ldflags from scripts/contract-revision.sh.
// (see the Makefile). Empty means an unstamped build; nothing is published then.
var ContractRevision string

// CheckoutDir is the source checkout that produced this installed binary.
var CheckoutDir string
