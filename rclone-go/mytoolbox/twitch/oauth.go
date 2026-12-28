// Twitch OAuth token exchange and refresh helpers.

package twitch

import (
	"context"
	"fmt"
	"log/slog"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"golang.org/x/oauth2"
)

func (n *Notifier) ensureOAuthClient(ctx context.Context) (*http.Client, error) {
	if n.testMode {
		return n.client, nil
	}
	if client := n.cachedOAuthClient(); client != nil {
		return client, nil
	}

	if ctx == nil {
		ctx = context.Background()
	}
	if strings.TrimSpace(n.cfg.TwitchNotifier.ClientID) == "" || strings.TrimSpace(n.cfg.TwitchNotifier.ClientSecret) == "" {
		return nil, fmt.Errorf("missing Twitch client credentials")
	}

	n.refreshMu.Lock()
	defer n.refreshMu.Unlock()

	if client := n.cachedOAuthClient(); client != nil {
		return client, nil
	}

	oauthCtx := context.WithValue(ctx, oauth2.HTTPClient, n.client)
	baseSource := n.oauthConfig.TokenSource(oauthCtx)
	token, err := baseSource.Token()
	if err != nil {
		return nil, err
	}
	client := oauth2.NewClient(oauthCtx, oauth2.ReuseTokenSource(token, baseSource))

	n.oauthMu.Lock()
	n.oauthClient = client
	n.oauthMu.Unlock()

	slog.Debug("Twitch Notifier: OAuth client initialized", "expiry", token.Expiry)
	return client, nil
}

func (n *Notifier) cachedOAuthClient() *http.Client {
	n.oauthMu.RLock()
	defer n.oauthMu.RUnlock()
	return n.oauthClient
}

func (n *Notifier) resetOAuthClient() {
	n.oauthMu.Lock()
	n.oauthClient = nil
	n.oauthMu.Unlock()
}

func (n *Notifier) getUserAvatarURL(ctx context.Context, userLogin string) string {
	if n.testMode {
		return "http://test.avatar.url/test.png"
	}

	apiClient, err := n.ensureOAuthClient(ctx)
	if err != nil {
		slog.Warn("Twitch Notifier: failed to initialize OAuth client for avatar lookup", "channel", userLogin, "error", err)
		return ""
	}

	apiURL := fmt.Sprintf("%s/users?login=%s", n.apiBase(), url.QueryEscape(userLogin))
	var result usersResponse
	status, err := httputil.GetJSON(ctx, apiClient, apiURL, &result, httputil.Header(twitchClientIDHeader, n.clientID()))
	if err != nil {
		if status == http.StatusUnauthorized || status == http.StatusForbidden {
			n.resetOAuthClient()
		}
		if ctx.Err() == nil {
			slog.Warn("Twitch Notifier: avatar lookup failed", "channel", userLogin, "status", status, "error", err)
		}
		return ""
	}
	if len(result.Data) > 0 {
		matched := result.Data[0]
		n.mu.Lock()
		if n.state.userIDs == nil {
			n.state.userIDs = make(map[string]string)
		}
		for _, u := range result.Data {
			login := strings.ToLower(strings.TrimSpace(u.Login))
			if login != "" && u.ID != "" {
				n.state.userIDs[login] = u.ID
			}
			if strings.EqualFold(u.Login, userLogin) {
				matched = u
			}
		}
		if matched.Login == "" && matched.ID != "" {
			n.state.userIDs[strings.ToLower(userLogin)] = matched.ID
		}
		n.mu.Unlock()
		return matched.ProfileImageURL
	}
	return ""
}

func (n *Notifier) downloadAvatar(ctx context.Context, urlStr, dest string) {
	data, _, err := httputil.Get(ctx, n.client, urlStr)
	if err != nil {
		if ctx.Err() == nil {
			slog.Warn("Twitch Notifier: avatar download failed", "url", urlStr, "error", err)
		}
		return
	}
	if err := os.MkdirAll(filepath.Dir(dest), 0o750); err != nil {
		slog.Warn("Twitch Notifier: failed to create avatar directory", "path", filepath.Dir(dest), "error", err)
		return
	}
	if err := omnitray.WriteFileAtomic(dest, data, 0o644); err != nil {
		slog.Warn("Twitch Notifier: failed to commit avatar file", "path", dest, "error", err)
	}
}

func (n *Notifier) savePersistentState() {
	n.mu.RLock()
	defer n.mu.RUnlock()
	if err := omnitray.WriteJSONFile(n.persistenceFile, n.state.channelStatus, 0o644); err != nil {
		slog.Warn("Twitch Notifier: failed to commit live-state cache", "path", n.persistenceFile, "error", err)
	}
}
