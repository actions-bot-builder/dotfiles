// Package privateenv reads secrets from the private dotfiles checkout without
// treating its .env file as executable shell code.
package privateenv

import (
	"bufio"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
)

const (
	privateRepoVariable = "DOTFILES_PRIVATE_REPO"
	syncRepoVariable    = "DOTFILES_SYNC_REPO"
)

// Lookup prefers the named process environment variable, then the matching
// key in DOTFILES_PRIVATE_REPO/.env. An explicitly empty environment value
// overrides the file, allowing a caller to disable a credential.
func Lookup(name string) (string, bool) {
	if !validName(name) {
		return "", false
	}
	if value, ok := os.LookupEnv(name); ok {
		return strings.TrimSpace(value), true
	}
	return lookupFile(name)
}

func lookupFile(name string) (string, bool) {
	path, ok := privateEnvPath()
	if !ok {
		return "", false
	}
	info, err := os.Lstat(path)
	if err != nil || info.Mode()&fs.ModeSymlink != 0 || !info.Mode().IsRegular() {
		return "", false
	}
	file, err := os.Open(path)
	if err != nil {
		return "", false
	}

	scanner := bufio.NewScanner(file)
	scanner.Buffer(make([]byte, 4096), 1<<20)
	var value string
	found := false
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		line = strings.TrimSpace(strings.TrimPrefix(line, "export "))
		key, raw, ok := strings.Cut(line, "=")
		if !ok || strings.TrimSpace(key) != name {
			continue
		}
		parsed, ok := parseValue(strings.TrimSpace(raw))
		if !ok {
			continue
		}
		value, found = parsed, true
	}
	scanErr := scanner.Err()
	closeErr := file.Close()
	if scanErr != nil || closeErr != nil {
		return "", false
	}
	return value, found
}

func parseValue(raw string) (string, bool) {
	if raw == "" {
		return "", true
	}
	quote := raw[0]
	if quote != '\'' && quote != '"' {
		return raw, true
	}
	if len(raw) < 2 || raw[len(raw)-1] != quote {
		return "", false
	}
	return raw[1 : len(raw)-1], true
}

func privateEnvPath() (string, bool) {
	repo := strings.TrimSpace(os.Getenv(privateRepoVariable))
	if repo == "" {
		return "", false
	}
	if repo == "~" || strings.HasPrefix(repo, "~/") {
		home, err := os.UserHomeDir()
		if err != nil || home == "" {
			return "", false
		}
		if repo == "~" {
			repo = home
		} else {
			repo = filepath.Join(home, strings.TrimPrefix(repo, "~/"))
		}
	}
	if !filepath.IsAbs(repo) {
		return "", false
	}
	repo, err := canonicalPath(repo)
	if err != nil {
		return "", false
	}
	syncRepo := strings.TrimSpace(os.Getenv(syncRepoVariable))
	if syncRepo != "" {
		if syncPath, err := canonicalPath(syncRepo); err == nil && syncPath == repo {
			return "", false
		}
	}
	return filepath.Join(repo, ".env"), true
}

func canonicalPath(path string) (string, error) {
	absolute, err := filepath.Abs(filepath.Clean(path))
	if err != nil {
		return "", err
	}
	if resolved, err := filepath.EvalSymlinks(absolute); err == nil {
		return filepath.Clean(resolved), nil
	}
	return filepath.Clean(absolute), nil
}

func validName(name string) bool {
	if name == "" {
		return false
	}
	for i, char := range name {
		if (char >= 'A' && char <= 'Z') || char == '_' || (i > 0 && char >= '0' && char <= '9') {
			continue
		}
		return false
	}
	return true
}
