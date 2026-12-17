#!/usr/bin/env bash
set -euo pipefail

UNIT="${1:-commonui-wails-bench.scope}"

CGROUP="$(systemctl --user show "$UNIT" \
    --property=ControlGroup \
    --value)"

if [[ -z "$CGROUP" || ! -d "/sys/fs/cgroup$CGROUP" ]]; then
    echo "Application cgroup not found: $UNIT" >&2
    exit 1
fi

while read -r pid; do
    cat "/proc/$pid/smaps_rollup" 2>/dev/null || true
done < <(
    find "/sys/fs/cgroup$CGROUP" \
        -name cgroup.procs \
        -exec cat {} + |
        sort -nu
) | awk '
    /^Pss:/           { pss += $2 }
    /^Rss:/           { rss += $2 }
    /^Private_Clean:/ { uss += $2 }
    /^Private_Dirty:/ { uss += $2 }
    END {
        printf "PSS: %.2f MiB\n", pss / 1024
        printf "RSS: %.2f MiB\n", rss / 1024
        printf "USS: %.2f MiB\n", uss / 1024
    }
'
