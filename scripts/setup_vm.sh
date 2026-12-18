#!/usr/bin/env bash
# Run as the Ubuntu user who will own and run the project.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
for option in "$@"; do
    case "$option" in
        --install-deps)
            sudo apt-get update
            sudo apt-get install -y build-essential libssl-dev python3 ufw open-vm-tools
            ;;
        --disable-firewall)
            sudo ufw disable
            sudo ufw status verbose
            ;;
        *) echo "Usage: bash scripts/setup_vm.sh [--install-deps] [--disable-firewall]" >&2; exit 2 ;;
    esac
done
for program in gcc make python3; do
    command -v "$program" >/dev/null || { echo "Missing $program; use --install-deps" >&2; exit 1; }
done
mkdir -p data/server
bash scripts/build.sh
printf '\nUbuntu user: %s\nProject: %s\n' "$(id -un)" "$PWD"
printf 'IPv4 addresses: '
hostname -I
printf 'Next: make test; python3 tools/protocol_test.py selftest\n'
