#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
root="$PWD"
demo="$root/.demo"
case "${1:-}" in
    init)
        mkdir -p "$demo"/{server,a/downloads,b/downloads,source}
        for entry in 'a 20' 'b 10'; do
            read -r peer identity <<< "$entry"
            if [[ ! -e "$demo/$peer/id.txt" ]]; then
                printf '%s\n' "$identity" > "$demo/$peer/id.txt"
            fi
        done
        python3 - "$demo/source" <<'PY'
from pathlib import Path
import sys
directory = Path(sys.argv[1])
for name, content in {
    "hello.txt": b"Hello from P2P file sharing!\n",
    "empty.bin": b"",
    "sample +%.bin": bytes(range(256)) * 1025 + b"<end> 0\r\n\x00",
}.items():
    path = directory / name
    if not path.exists():
        path.write_bytes(content)
PY
        echo 'Demo prepared. Start server, a and b in three separate terminals.'
        ;;
    server)
        [[ -d "$demo/server" ]] || { echo 'Run: bash scripts/demo.sh init' >&2; exit 1; }
        exec "$root/server" --bind "${BIND_IP:-0.0.0.0}" --port "${SERVER_PORT:-9000}" \
            --accounts "$demo/server/accounts.db" --log "$demo/server/service.log"
        ;;
    a|b)
        peer="$1"
        [[ -d "$demo/$peer" ]] || { echo 'Run: bash scripts/demo.sh init' >&2; exit 1; }
        port=9001
        [[ "$peer" == b ]] && port=9002
        exec "$root/client" --server "${SERVER_IP:-127.0.0.1}" --port "${SERVER_PORT:-9000}" \
            --peer-port "$port" --config "$demo/$peer/id.txt" \
            --index "$demo/$peer/index.txt" --downloads "$demo/$peer/downloads"
        ;;
    *) echo 'Usage: bash scripts/demo.sh {init|server|a|b}' >&2; exit 2 ;;
esac
