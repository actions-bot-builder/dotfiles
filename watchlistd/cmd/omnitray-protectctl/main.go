// omnitray-protectctl controls watchlistd's protected media folders.
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"strings"
	"time"
)

const defaultBaseURL = "http://127.0.0.1:8787"

type folderView struct {
	Path          string `json:"path"`
	CanonicalPath string `json:"canonical_path"`
	State         string `json:"state"`
	Protected     bool   `json:"protected"`
	LastError     string `json:"last_error,omitempty"`
}

type statusView struct {
	Available        bool         `json:"available"`
	TempSuffix       string       `json:"temp_suffix"`
	ProtectedCount   int          `json:"protected_count"`
	Degraded         bool         `json:"degraded"`
	RegistryReadOnly bool         `json:"registry_read_only"`
	RegistryError    string       `json:"registry_error,omitempty"`
	SaveError        string       `json:"save_error,omitempty"`
	Folders          []folderView `json:"folders"`
}

type checkView struct {
	Protected bool        `json:"protected"`
	Folder    *folderView `json:"folder,omitempty"`
}

func usage() {
	fmt.Fprintln(os.Stderr, `Usage: omnitray-protectctl [--json] <command>

Commands:
  status                 show protection health and folders
  list                   list protected folders
  check <path>           exit 0 when path is inside a protected folder
  protect <folder>       manually protect a folder
  unprotect <folder>     restore a folder and disable its protection
  recover                reconcile mounts and retry failed protection
  delete --confirm <path>...
                         permanently delete confirmed selections from a
                         protected folder (normal deletion stays blocked)`)
}

func baseURL() string {
	if value := strings.TrimSpace(os.Getenv("WATCHLISTD_URL")); value != "" {
		return strings.TrimRight(value, "/")
	}
	return defaultBaseURL
}

func request(ctx context.Context, method, path string, body any) ([]byte, error) {
	var reader io.Reader
	if body != nil {
		encoded, err := json.Marshal(body)
		if err != nil {
			return nil, err
		}
		reader = bytes.NewReader(encoded)
	}
	// WATCHLISTD_URL intentionally selects the local daemon; this is not a
	// server-side request forgery boundary.
	req, err := http.NewRequestWithContext(ctx, method, baseURL()+path, reader) //nolint:gosec // local daemon URL from user environment
	if err != nil {
		return nil, err
	}
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	client := &http.Client{Timeout: 15 * time.Second}
	resp, err := client.Do(req) //nolint:gosec // request targets the configured local watchlistd daemon
	if err != nil {
		return nil, fmt.Errorf("contact watchlistd: %w", err)
	}
	defer func() { _ = resp.Body.Close() }()
	data, err := io.ReadAll(io.LimitReader(resp.Body, 4<<20))
	if err != nil {
		return nil, err
	}
	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		var apiErr struct {
			Error string `json:"error"`
		}
		if json.Unmarshal(data, &apiErr) == nil && apiErr.Error != "" {
			return nil, fmt.Errorf("%s", apiErr.Error)
		}
		return nil, fmt.Errorf("watchlistd returned %s", resp.Status)
	}
	return data, nil
}

func printStatus(status statusView) {
	state := "ok"
	if status.Degraded {
		state = "degraded"
	}
	fmt.Printf("Protection: %s\n", state)
	fmt.Printf("Temporary suffix: %s\n", status.TempSuffix)
	fmt.Printf("Protected folders: %d\n", status.ProtectedCount)
	if status.RegistryError != "" {
		fmt.Printf("Registry error: %s\n", status.RegistryError)
	}
	if status.SaveError != "" {
		fmt.Printf("Registry save error: %s\n", status.SaveError)
	}
	for _, folder := range status.Folders {
		line := fmt.Sprintf("  %-16s %s", folder.State, folder.Path)
		if folder.Protected {
			line += " [protected]"
		}
		if folder.LastError != "" {
			line += " (" + folder.LastError + ")"
		}
		fmt.Println(line)
	}
}

func run(args []string) int {
	jsonOutput := false
	filtered := make([]string, 0, len(args))
	for _, arg := range args {
		if arg == "--json" {
			jsonOutput = true
			continue
		}
		filtered = append(filtered, arg)
	}
	if len(filtered) == 0 {
		usage()
		return 2
	}
	command := filtered[0]
	rest := filtered[1:]
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	switch command {
	case "status":
		data, err := request(ctx, http.MethodGet, "/api/protection/status", nil)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		if jsonOutput {
			fmt.Println(string(data))
			return 0
		}
		var status statusView
		if err := json.Unmarshal(data, &status); err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		printStatus(status)
		return 0
	case "list":
		data, err := request(ctx, http.MethodGet, "/api/protection/folders", nil)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		if jsonOutput {
			fmt.Println(string(data))
			return 0
		}
		var payload struct {
			Folders []folderView `json:"folders"`
		}
		if err := json.Unmarshal(data, &payload); err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		for _, folder := range payload.Folders {
			marker := "no"
			if folder.Protected {
				marker = "yes"
			}
			fmt.Printf("%s\t%s\t%s\n", folder.State, marker, folder.Path)
		}
		return 0
	case "check":
		if len(rest) != 1 {
			usage()
			return 2
		}
		data, err := request(ctx, http.MethodGet, "/api/protection/check?path="+url.QueryEscape(rest[0]), nil)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 2
		}
		if jsonOutput {
			fmt.Println(string(data))
		}
		var check checkView
		if err := json.Unmarshal(data, &check); err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 2
		}
		if check.Protected && check.Folder != nil && !jsonOutput {
			fmt.Println(check.Folder.Path)
		}
		if check.Protected {
			return 0
		}
		return 1
	case "protect", "unprotect":
		if len(rest) != 1 {
			usage()
			return 2
		}
		endpoint := "/api/protection/protect"
		if command == "unprotect" {
			endpoint = "/api/protection/unprotect"
		}
		data, err := request(ctx, http.MethodPost, endpoint, map[string]string{"path": rest[0]})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		if jsonOutput {
			fmt.Println(string(data))
			return 0
		}
		fmt.Printf("%s: %s\n", command, rest[0])
		return 0
	case "recover":
		data, err := request(ctx, http.MethodPost, "/api/protection/recover", map[string]any{})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		if jsonOutput {
			fmt.Println(string(data))
			return 0
		}
		fmt.Println("Protection recovery complete.")
		return 0
	case "delete":
		confirmed := false
		paths := make([]string, 0, len(rest))
		for _, arg := range rest {
			if arg == "--confirm" {
				confirmed = true
				continue
			}
			paths = append(paths, arg)
		}
		if !confirmed || len(paths) == 0 {
			fmt.Fprintln(os.Stderr, "delete requires --confirm and at least one path")
			return 2
		}
		data, err := request(ctx, http.MethodPost, "/api/protection/delete", map[string]any{
			"paths": paths, "confirm": true,
		})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		if jsonOutput {
			fmt.Println(string(data))
			return 0
		}
		fmt.Printf("Deleted %d selected item(s).\n", len(paths))
		return 0
	default:
		usage()
		return 2
	}
}

func main() {
	os.Exit(run(os.Args[1:]))
}
