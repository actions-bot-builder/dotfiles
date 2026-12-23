// CLI helpers for editing Telegram channel filter lists.

package main

import (
	"context"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/telegramfilter"
)

type repeatableString []string

func (r *repeatableString) String() string { return strings.Join(*r, ", ") }

func (r *repeatableString) Set(value string) error {
	*r = append(*r, value)
	return nil
}

// runTelegramFilterCommand prints current public-channel matches without
// touching persistent state or sending anything. It is the manual check used
// to validate a query against today's posts.
func runTelegramFilterCommand(args []string, cfg *config.AppConfig) bool {
	if len(args) == 0 || args[0] != "telegram-filter" {
		return false
	}

	flags := flag.NewFlagSet("telegram-filter", flag.ContinueOnError)
	flags.SetOutput(io.Discard)
	var channelArgs repeatableString
	flags.Var(&channelArgs, "channel", "public channel username or t.me URL (repeatable)")
	if err := flags.Parse(args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}

	queries := cfg.Telegram.Filter.Queries
	if len(queries) == 0 {
		fmt.Fprintln(os.Stderr, "telegram.filter.queries is empty")
		os.Exit(2)
	}
	channels := cfg.Telegram.Filter.Channels
	if len(channelArgs) > 0 {
		channels = make([]string, 0, len(channelArgs))
		for _, raw := range channelArgs {
			channel, err := config.NormalizeTelegramChannel(raw)
			if err != nil {
				fmt.Fprintf(os.Stderr, "invalid channel %q: %v\n", raw, err)
				os.Exit(2)
			}
			channels = append(channels, channel)
		}
	}
	if len(channels) == 0 {
		fmt.Fprintln(os.Stderr, "telegram.filter.channels is empty")
		os.Exit(2)
	}

	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	client := &http.Client{Timeout: 30 * time.Second}
	preview := telegramfilter.NewPreviewClient(client)

	total := 0
	for _, channel := range channels {
		posts, err := preview.Posts(ctx, channel, 0)
		if err != nil {
			cancel()
			fmt.Fprintf(os.Stderr, "failed to read @%s: %v\n", channel, err)
			os.Exit(1)
		}
		for _, post := range posts {
			if !telegramfilter.Matches(post.Text, queries) {
				continue
			}
			total++
			published := "unknown date"
			if !post.PublishedAt.IsZero() {
				published = post.PublishedAt.Format(time.RFC3339)
			}
			fmt.Printf("%s  %s\n%s\n\n", published, post.URL, post.Text)
		}
	}
	cancel()
	if total == 0 {
		fmt.Println("No matches.")
	} else {
		fmt.Printf("%d match(es).\n", total)
	}
	return true
}
