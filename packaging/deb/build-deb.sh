#!/bin/sh
# Build in scratch space, never install into the running system.
set -eu
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -x "$HOME/.local/bin/heavy" ]; then
    exec "$HOME/.local/bin/heavy" python3 "$script_dir/build.py" "$@"
fi
exec python3 "$script_dir/build.py" "$@"
