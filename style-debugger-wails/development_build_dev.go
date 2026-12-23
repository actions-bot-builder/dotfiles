//go:build !production

package main

func devWindowTitle(title string) string {
	if title == "" || len(title) >= len(" (DEVELOPMENT)") && title[len(title)-len(" (DEVELOPMENT)"):] == " (DEVELOPMENT)" {
		return title
	}
	return title + " (DEVELOPMENT)"
}
