// Configuration for the L4D2 server scraper plugin.

package l4d2

import toolboxconfig "github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"

// Config is the L4D2 scraper configuration from mytoolbox's config.yaml.
type Config = toolboxconfig.L4D2Config

// DefaultPollingMinutes is the default time between server refetches.
const DefaultPollingMinutes = toolboxconfig.DefaultL4D2PollingMinutes
