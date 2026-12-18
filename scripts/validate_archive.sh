#!/usr/bin/env bash
# Verify the submitted archive, with a fresh build on a native Linux filesystem.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
project="$PWD"
archive="${1:-$project/dist/p2p-source.tar.gz}"
logs="$project/dist/validation"
mkdir -p "$logs"
verify_dir="$(mktemp -d /var/tmp/p2p-submission.XXXXXX)"
tar -xzf "$archive" -C "$verify_dir"
cd "$verify_dir/p2p-file-sharing"
printf 'Validation source directory: %s\n' "$PWD" | tee "$logs/environment.log"
cat /etc/os-release >> "$logs/environment.log"
id >> "$logs/environment.log"
for script in scripts/*.sh; do bash -n "$script"; done
make clean
bash scripts/build.sh > "$logs/build.log" 2>&1
make test > "$logs/make-test.log" 2>&1
python3 tools/protocol_test.py selftest > "$logs/protocol-test.log" 2>&1
bash scripts/demo.sh init > "$logs/demo-init.log" 2>&1
echo 'ALL ARCHIVE VALIDATION CHECKS PASSED'
tail -n 5 "$logs/make-test.log"
tail -n 4 "$logs/protocol-test.log"
echo "Detailed logs: $logs"
echo "Extracted source retained for inspection: $verify_dir/p2p-file-sharing"
