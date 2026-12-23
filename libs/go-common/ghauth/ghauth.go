// Package ghauth supplies GitHub credentials shared by dotfiles applications.
package ghauth

import (
	"os"
	"strings"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/privateenv"
)

// Token returns a GitHub token from the process environment or the private
// dotfiles repository. It never reads credentials from an application data
// checkout and never invokes the gh CLI.
func Token() string {
	var environmentSet bool
	for _, name := range []string{"GH_TOKEN", "GITHUB_TOKEN"} {
		value, ok := os.LookupEnv(name)
		if !ok {
			continue
		}
		environmentSet = true
		if value = strings.TrimSpace(value); value != "" {
			return value
		}
	}
	if environmentSet {
		return ""
	}
	token, _ := privateenv.Lookup("GH_TOKEN")
	return strings.TrimSpace(token)
}
