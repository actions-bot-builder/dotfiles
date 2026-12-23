// Builds terminal scripts for quick actions.

package utilities

import "strings"

func quickActionTerminalScript(command string) string {
	return strings.Join([]string{
		command,
		"status=$?",
		"if [[ $status -ne 0 ]]; then echo; echo \"Command failed with exit code $status\"; read -r -p 'Press Enter to close terminal...' _; fi",
	}, "; ")
}
