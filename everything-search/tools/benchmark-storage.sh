#!/usr/bin/env bash
set -euo pipefail

target=""
size_mib=128
seconds=5
confirmed=0

usage() {
	cat <<'EOF'
Usage:
  tools/benchmark-storage.sh --target /path/on/drive --confirm-write [options]

Options:
  --size-mib N     Temporary fio data file size in MiB, default: 128
  --seconds N      Runtime of each measured workload, default: 5
  --confirm-write  Required acknowledgement: this writes and deletes test data
EOF
}

while (($#)); do
	case "$1" in
	--target)
		target="${2:?missing target path}"
		shift 2
		;;
	--size-mib)
		size_mib="${2:?missing size}"
		shift 2
		;;
	--seconds)
		seconds="${2:?missing seconds}"
		shift 2
		;;
	--confirm-write)
		confirmed=1
		shift
		;;
	--help | -h)
		usage
		exit 0
		;;
	*)
		echo "Unknown option: $1" >&2
		usage >&2
		exit 2
		;;
	esac
done

[[ -n "$target" ]] || {
	echo "--target is required" >&2
	exit 2
}

[[ "$confirmed" -eq 1 ]] || {
	echo "--confirm-write is required" >&2
	exit 2
}

[[ "$size_mib" =~ ^[1-9][0-9]*$ ]] && ((size_mib >= 64)) || {
	echo "--size-mib must be an integer of at least 64 MiB" >&2
	exit 2
}

[[ "$seconds" =~ ^[1-9][0-9]*$ ]] || {
	echo "--seconds must be a positive integer" >&2
	exit 2
}

command -v fio >/dev/null || {
	echo "fio is required; run 'make perf-setup' from the everything-search directory" >&2
	exit 127
}

command -v findmnt >/dev/null || {
	echo "findmnt is required" >&2
	exit 127
}

command -v python3 >/dev/null || {
	echo "python3 is required" >&2
	exit 127
}

target="$(realpath "$target")"

[[ -d "$target" ]] || {
	echo "Target is not a directory: $target" >&2
	exit 2
}

available_kib="$(df -Pk "$target" | awk 'NR == 2 { print $4 }')"
required_kib=$((size_mib * 1024 * 2))

if ((available_kib < required_kib)); then
	echo "Need at least $((required_kib / 1024)) MiB free; only $((available_kib / 1024)) MiB is available." >&2
	exit 2
fi

source="$(findmnt -no SOURCE -T "$target")"
fstype="$(findmnt -no FSTYPE -T "$target")"
mountpoint="$(findmnt -no TARGET -T "$target")"
timestamp="$(date -u +%Y%m%dT%H%M%SZ)"
output_dir="${XDG_STATE_HOME:-$HOME/.local/state}/everything-search/perf/$timestamp"

mkdir -p "$output_dir"

test_file="$target/.everything-search-fio-${timestamp}-$$.dat"

cleanup() {
	rm -f "$test_file"
}

trap cleanup EXIT INT TERM

cat >"$output_dir/environment.txt" <<EOF
target=$target
mountpoint=$mountpoint
source=$source
filesystem=$fstype
kernel=$(uname -r)
fio=$(fio --version)
size_mib=$size_mib
seconds=$seconds
EOF

echo "Target: $target"
echo "Mount: $mountpoint ($source, $fstype)"
echo "Data file: $test_file"
echo "Results: $output_dir"
echo "Writing and deleting a temporary ${size_mib} MiB file."

fio --name=prepare \
	--filename="$test_file" \
	--size="${size_mib}M" \
	--rw=write \
	--bs=1M \
	--ioengine=sync \
	--direct=1 \
	--fdatasync=1 \
	--numjobs=1 \
	--group_reporting \
	--output-format=json \
	--output="$output_dir/prepare.json"

run_fio() {
	local name="$1"
	local rw="$2"
	local bs="$3"
	local iodepth="$4"

	shift 4

	fio --name="$name" \
		--filename="$test_file" \
		--size="${size_mib}M" \
		--rw="$rw" \
		--bs="$bs" \
		--ioengine=libaio \
		--direct=1 \
		--time_based=1 \
		--runtime="$seconds" \
		--ramp_time=1 \
		--iodepth="$iodepth" \
		--numjobs=1 \
		--group_reporting \
		--randrepeat=0 \
		--norandommap \
		"$@" \
		--output-format=json \
		--output="$output_dir/$name.json"
}

run_fio sequential-read read 1M 32
run_fio random-read randread 4k 32
run_fio random-write randwrite 4k 32
run_fio mixed-70r-30w randrw 4k 32 --rwmixread=70

python3 - "$output_dir" <<'PY'
import json
import sys
from pathlib import Path

directory = Path(sys.argv[1])
rows = []

for path in sorted(directory.glob("*.json")):
    if path.name == "prepare.json":
        continue

    job = json.loads(path.read_text(encoding="utf-8"))["jobs"]
    read = job["read"]
    write = job["write"]

    rows.append(
        (
            path.stem,
            read.get("bw_bytes", 0) / 1024 / 1024,
            write.get("bw_bytes", 0) / 1024 / 1024,
            read.get("iops", 0),
            write.get("iops", 0),
            max(
                read.get("lat_ns", {}).get("mean", 0),
                write.get("lat_ns", {}).get("mean", 0),
            )
            / 1_000_000,
        )
    )

report = directory / "summary.tsv"

with report.open("w", encoding="utf-8") as handle:
    handle.write(
        "workload\tread_mib_s\twrite_mib_s\t"
        "read_iops\twrite_iops\tmean_latency_ms\n"
    )
    for row in rows:
        handle.write("%s\t%.2f\t%.2f\t%.0f\t%.0f\t%.3f\n" % row)

print(report.read_text(encoding="utf-8"), end="")
PY

echo "Completed. Compare summary.tsv only when drive, filesystem, kernel, fio version, size, duration, and workload are equivalent."
