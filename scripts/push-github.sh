#!/usr/bin/env bash
# Push this tree to a GitHub repository.
#
# Usage:
#   scripts/push-github.sh git@github.com:<user>/<repo>.git     # SSH
#   scripts/push-github.sh https://github.com/<user>/<repo>.git # HTTPS (asks for a PAT)
#
# The repository must already exist on GitHub (create it empty, no README).
set -euo pipefail

if [ $# -ne 1 ]; then
  echo "usage: $0 <git-remote-url>" >&2
  exit 1
fi

URL="$1"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if [ ! -d .git ]; then
  echo "error: $ROOT is not a git repository" >&2
  exit 1
fi

# Point origin at the new repository (replace an existing origin if present).
if git remote get-url origin >/dev/null 2>&1; then
  git remote set-url origin "$URL"
else
  git remote add origin "$URL"
fi

echo "Pushing $(git rev-list --count HEAD) commit(s) to $URL ..."
git push -u origin HEAD:main

echo
echo "Done. Branch 'main' is now on GitHub."
