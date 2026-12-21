#!/usr/bin/env bash
# Checks scripts/release-version.sh against a scratch repository: the bump rules, release candidates, forced bumps and
# the cases with nothing to release. Needs git and git-cliff; GIT_CLIFF names the command (default git-cliff), for
# example GIT_CLIFF="uvx git-cliff==2.14.2".
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/scripts" "$work/.github"
cp "$here/scripts/release-version.sh" "$work/scripts/"
cp "$here/.github/cliff.toml" "$work/.github/"
cd "$work"
git init -q -b main
git config user.email test@example.com
git config user.name test
git config commit.gpgsign false
git config tag.gpgsign false

commit() { git commit -q --allow-empty -m "$1"${2:+ -m "$2"}; }
version() { scripts/release-version.sh "$@" 2> /dev/null; }
failures=0
expect() { # description, expected output, command...
  local what=$1 want=$2 got
  shift 2
  got=$("$@" 2> /dev/null || echo FAIL)
  if [ "$got" = "$want" ]; then echo "ok   $what"; else echo "FAIL $what: wanted '$want', got '$got'"; failures=$((failures + 1)); fi
}

commit "feat: first"
commit "fix(ble): second"
expect "first release is 0.1.0" 0.1.0 version release
expect "first release candidate" 0.1.0-rc.1 version prerelease
git tag -a v0.1.0 -m v0.1.0
expect "nothing new since the tag" FAIL version release

commit "added things without a conventional message"
expect "no conventional commit since the tag" FAIL version release
commit "docs: update the README"
expect "docs only is a patch" 0.1.1 version release
commit "fix(zigbee): report changes"
expect "fix is a patch" 0.1.1 version release
commit "feat(web): show the version"
expect "feat is a minor" 0.2.0 version release
expect "forced patch beats feat" 0.1.1 version release patch
expect "forced major" 1.0.0 version release major
expect "release candidate of the minor" 0.2.0-rc.1 version prerelease
git tag -a v0.2.0-rc.1 -m rc
expect "second release candidate" 0.2.0-rc.2 version prerelease
expect "a candidate is not the base of the next release" 0.2.0 version release

commit "refactor!: remove an option" "BREAKING CHANGE: the option is gone"
expect "breaking change is a major" 1.0.0 version release
expect "unknown type is refused" FAIL version nonsense

[ "$failures" -eq 0 ] && echo "all release version tests passed" || { echo "$failures failed"; exit 1; }
