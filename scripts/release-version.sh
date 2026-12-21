#!/usr/bin/env bash
# Prints the version of the next release.
# Usage: scripts/release-version.sh <release|prerelease> [auto|major|minor|patch]
#
# auto (the default) takes the bump from the Conventional Commits since the last final release tag (vX.Y.Z), which
# git-cliff reads with the rules in .github/cliff.toml: a breaking change is major, feat is minor, anything else is
# patch. major, minor or patch force the bump instead. A release candidate is X.Y.Z-rc.N, where N counts the
# candidates of that version so far; release candidates never serve as the base of the next version.
# Run it in a clone with the full history and the tags. GIT_CLIFF names the git-cliff command, default git-cliff.
set -euo pipefail
cd "$(dirname "$0")/.."

kind=${1:?usage: release-version.sh <release|prerelease> [auto|major|minor|patch]}
bump=${2:-auto}
[[ $kind == release || $kind == prerelease ]] || { echo "unknown release type: $kind" >&2; exit 1; }
[[ $bump =~ ^(auto|major|minor|patch)$ ]] || { echo "unknown bump: $bump" >&2; exit 1; }
read -r -a cliff <<< "${GIT_CLIFF:-git-cliff}"

# The last final release; release candidates have a "-" in the tag.
last=$(git describe --tags --abbrev=0 --match 'v[0-9]*.[0-9]*.[0-9]*' --exclude '*-*' HEAD 2> /dev/null || true)
if [ -n "$last" ] && [ "$(git rev-list --count "$last..HEAD")" -eq 0 ]; then
  echo "nothing to release: no commits since $last" >&2
  exit 1
fi

if [ "$bump" = auto ]; then
  next=$("${cliff[@]}" --config .github/cliff.toml --bumped-version 2> /dev/null | tail -n 1)
  next=${next#v}
  if [ -n "$last" ] && [ "$next" = "${last#v}" ]; then
    echo "nothing to release: no Conventional Commits since $last" >&2
    exit 1
  fi
else
  IFS=. read -r major minor patch <<< "${last#v}"
  major=${major:-0} minor=${minor:-0} patch=${patch:-0}
  case $bump in
    major) next="$((major + 1)).0.0" ;;
    minor) next="$major.$((minor + 1)).0" ;;
    patch) next="$major.$minor.$((patch + 1))" ;;
  esac
fi

if [ "$kind" = prerelease ]; then
  candidates=$(git tag --list "v$next-rc.*" | wc -l | tr -d ' ')
  next="$next-rc.$((candidates + 1))"
fi
echo "$next"
