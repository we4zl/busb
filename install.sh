#!/usr/bin/env bash
set -euo pipefail

case "${1:-}" in
    -h|--help)
        echo "Usage: $0"
        echo "Build and install busb in /usr/local/bin (requires Make and build dependencies)."
        exit 0
        ;;
esac
if (( $# > 0 )); then
    echo "Usage: $0" >&2
    exit 1
fi

project_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
make -C "$project_dir" build/busb

if (( EUID == 0 )) || [[ -w /usr/local/bin ]]; then
    install -Dm755 "$project_dir/build/busb" /usr/local/bin/busb
else
    sudo install -Dm755 "$project_dir/build/busb" /usr/local/bin/busb
fi

echo "Installed busb to /usr/local/bin/busb."
case ":${PATH:-}:" in
    *:/usr/local/bin:*) echo "Run: busb --demo" ;;
    *) echo 'Add /usr/local/bin to your PATH: export PATH="/usr/local/bin:$PATH"' ;;
esac
