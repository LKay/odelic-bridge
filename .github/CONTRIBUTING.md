# Contributing

How to set up a development machine, make a change, and get it merged. For what the firmware does and how to use it,
see the [README](../README.md).

## Tools

Most work needs only Docker. The rest are for specific jobs.

| Tool | Needed for | macOS (Homebrew) | Linux (Debian/Ubuntu) |
|---|---|---|---|
| Git | everything | `brew install git` | `sudo apt install git` |
| Docker | building the firmware (8 GB of memory and 20 GB of disk for the builder image) | [Docker Desktop](https://docs.docker.com/desktop/) | [Docker Engine](https://docs.docker.com/engine/install/) |
| make | the shortcuts in the `Makefile` | included with the Xcode command line tools (`xcode-select --install`) | `sudo apt install build-essential` |
| C++17 compiler (`g++` or `clang++`) | host tests, web page preview | Xcode command line tools | `sudo apt install build-essential clang` |
| Python 3 | web page preview server | included with macOS | `sudo apt install python3` |
| clang-format 18.1.3 | formatting (the version CI uses) | `brew install pipx` | `sudo apt install pipx` |
| shellcheck | linting `scripts/*.sh` | `brew install shellcheck` | `sudo apt install shellcheck` |
| [uv](https://docs.astral.sh/uv/) | flashing from the command line (`make flash` runs `uvx esptool`) and the serial monitor | `brew install uv` | see the uv documentation |
| Node.js (`npx`) | installing the agent skills | `brew install node` | `sudo apt install nodejs npm` |
| GnuPG | signing commits | `brew install gnupg` | `sudo apt install gnupg` |
| GitHub CLI `gh` (optional) | pull requests, uploading your signing key | `brew install gh` | see the `gh` documentation |

Building without Docker needs ESP-IDF and esp-matter instead; see the README ("Without Docker").

## Get the code and check your setup
```sh
git clone git@github.com:LKay/odelic-bridge.git
cd odelic-bridge
npx skills install -a claude-code   # restore the locked agent skills, see below
make test                           # host tests, no ESP-IDF needed
make build BOARD=xiao_esp32c5 FLAVOR=zigbee   # the first run builds the builder image and takes a while
```

## The development loop
```sh
make test                                       # host tests (protocol, settings, forms, payloads, scheduling)
make preview MODE=normal                        # look at the web page on this computer
make build BOARD=xiao_esp32c5 FLAVOR=matter     # build in Docker; FLAVOR is matter, mqtt or zigbee
make flash BOARD=xiao_esp32c5 FLAVOR=matter PORT=/dev/cu.usbmodem1101
make monitor PORT=/dev/cu.usbmodem1101          # serial log
```

Formatting and linting, the same checks as CI (see `.github/workflows/ci.yml`):
```sh
pipx run --spec clang-format==18.1.3 clang-format -style=file -i main/*.cpp main/*.h test/*.cpp preview/*.cpp
shellcheck --severity=warning scripts/*.sh
```
Host tests with both compilers, with sanitizers:
```sh
for cxx in g++ clang++; do
  $cxx -std=gnu++17 -Wall -Wextra -Werror -fsanitize=address,undefined test/host_test.cpp -o /tmp/host_test && /tmp/host_test
done
```

## Making a change
1. Branch from `main`: `git switch -c <type>/<short-description>`, for example `fix/zigbee-report`.
2. Change the code. Put logic that needs no ESP-IDF in a header under `main/` with a test in `test/host_test.cpp`.
3. Check:
   - the host tests pass with `g++` and `clang++`, and `preview/render.cpp` compiles with the same flags and `-Imain`;
   - if you touched shared code (`main/odelic_ble.*`, `group.h`, `settings.h`, `config.*`, the web page), build **all
     three** firmwares: the C5 and C6 compile the same sources, but the compiled code differs;
   - if you touched the Bluetooth, Matter, Zigbee or MQTT behaviour, try it on a board. A successful build and a host
     test are not hardware validation; say in the pull request what you ran and on what.
4. Commit (next section), push, and open a pull request. CI must pass.

Rules that are easy to break:
- **Saved settings.** `main/settings.h` is stored in flash as laid out. Changing it discards the user's saved
  settings. Keep unused fields as `reserved_*` and say so in the change.
- **One Bluetooth connection** to one fixture reaches all of them (`main/ble_share.h`). Do not go back to one
  connection per fixture.
- **No credentials** in code, docs, tests or commits: Wi-Fi passwords, MQTT logins, lighting IDs, flash backups,
  captures. They are all in a flash backup.
- **Names.** The manufacturer is `ODELIC` in every firmware.
- Comments explain intent and constraints, not the code. Name constants with their unit (`_MS`, `_S`, `_BYTES`) and
  say whether a value comes from protocol evidence, a hardware limit or a chosen policy. Say what is not established.

## Commits
[Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/):

```
type(scope): summary in the imperative, no full stop

Optional body: what and why, not how.

Optional footer: BREAKING CHANGE: details, or references.
```
- **Types:** `feat`, `fix`, `docs`, `style`, `refactor`, `perf`, `test`, `build`, `ci`, `chore`, `revert`. Add `!` after
  the type or scope, or a `BREAKING CHANGE:` footer, for an incompatible change such as a settings layout change.
- **Scopes used here:** `matter`, `zigbee`, `mqtt`, `ble`, `web`, `build`, `docs`.
- Examples: `fix(zigbee): report attribute changes to the coordinator`, `feat(web): show the firmware version`,
  `build: move the Docker files into docker/`.
- Keep a commit to one change. Subjects are 72 characters or fewer.
- **Sign your commits.** Create a key (`gpg --quick-generate-key "Your Name <you@example.com>" ed25519 sign 3y`), add
  the public key and that email address to your GitHub account (`gh gpg-key add`, Settings > Emails), then
  `git config user.signingkey <key id>` and `git config commit.gpgsign true`. GitHub shows "Verified" once the email
  is verified. Use a passphrase for a key on a machine you share.

## Agent skills
The repository uses coding-agent skills from [skills.sh](https://skills.sh) (for example `conventional-commit`). They
are pinned in `skills-lock.json` (source repository, commit and content hash) and are **not committed**: the
folders in `.claude/skills/` and `.agents/skills/` are ignored by Git and restored from the lock file.

```sh
npx skills install -a claude-code        # restore the locked skills (Claude Code loads them from .claude/skills)
npx skills list                          # what is installed
npx skills update                        # move the locked skills to their latest versions, then commit skills-lock.json
npx skills add <repository> --skill <name> -a claude-code -y   # add one; commit skills-lock.json
```

- **Read a skill before you commit its lock entry.** A skill runs with the agent's permissions and can carry
  instructions from its authors. Read its `SKILL.md` and the security audit the installer prints. For example, the
  `conventional-commit` skill tells an agent to commit without asking; `AGENTS.md` overrides that step for this
  repository.
- If `npx` fails with `E401` or an invalid token, your own `~/.npmrc` has a stale registry token. Run the command with
  `npm_config_userconfig=/dev/null npm_config_registry=https://registry.npmjs.org/` in front, or fix the token.
- Do not edit an installed skill: the lock records its hash. Put local overrides in `AGENTS.md`.
- Some skills come with scripts that reach the network or change agent settings (the `hallmark` skill can install a
  `PostToolUse` hook into `.claude/settings.json`). Do not run those unless you want that; `AGENTS.md` says the same to
  agents.
- **A skill that belongs to this repository** goes in `.claude/skills/<name>/SKILL.md`. Git ignores that folder, so
  un-ignore the skill by name in `.gitignore` (the file shows an example line) and commit it with the skill.

## Adding things
- **A board:** copy a file in `config/boards/`, set `CONFIG_IDF_TARGET` and the pins.
- **A firmware:** a new flavor needs `config/sdkconfig.<flavor>.defaults`, an `ODELIC_FLAVOR` branch in
  `CMakeLists.txt` and `main/CMakeLists.txt`, a bridge that calls `odelic::ble_start` and uses `odelic::GroupTracker`,
  and a case in `scripts/build.sh`.
- **A build option:** add it to `main/Kconfig.projbuild` and to the options table in the README.

## Releasing
Releases are made by the **release** workflow (Actions > release > Run workflow, on `main`). Nothing is bumped or
tagged by hand. Only the repository owner can run it.

**What you choose**
- **type:** `release` makes a final release, version `X.Y.Z`. `prerelease` makes a release candidate, `X.Y.Z-rc.N`,
  marked as a pre-release on GitHub; it does not touch `CHANGELOG.md` and is not the base of the next release.
- **bump:** `auto` takes the next version from the commit messages since the last final release; `major`, `minor` or
  `patch` force it.
- **dry_run:** decides the version and builds everything, and publishes nothing. Use it first when in doubt: the run's
  summary shows the version and the release notes.

**How the version is decided** (rules in `.github/cliff.toml`, applied by `scripts/release-version.sh`): a breaking
change (`type!:` or a `BREAKING CHANGE:` footer) is a major bump, `feat` is minor, and every other Conventional Commit
is patch. A message that is not a Conventional Commit is ignored. With no commits to release, the run stops. The first
release is `0.1.0`. This is why the commit messages must be right: the squash-merge title of a pull request is the
message that counts, so write it as a Conventional Commit.

To see the next version from your clone: `GIT_CLIFF="uvx git-cliff==2.14.2" scripts/release-version.sh release`
(needs the tags: `git fetch --tags`). `GIT_CLIFF="uvx git-cliff==2.14.2" bash test/release_version_test.sh` runs the
rules against a scratch repository.

**What the workflow does**
1. *prepare*: decides the version and writes the release notes (the changelog entry of this release).
2. *build*: the same checks and builds as `ci`, for every XIAO board and firmware, with that version built in.
3. *publish*: only if every build passed. It commits `version.txt` and, for a final release, the new `CHANGELOG.md`
   entry (`chore(release): vX.Y.Z [skip ci]`; the marker stops `ci` from building `main` again), tags that commit `vX.Y.Z`, pushes both to `main` in one step, and creates the
   GitHub release with every file from `dist/` for the XIAO boards (`<name>.bin`, `<name>-update.bin`, bootloader,
   partition table, flasher arguments) and a `SHA256SUMS` file. The release notes are the changelog entry.

If a build fails, nothing is pushed: no commit, no tag, no release; fix the cause and run it again. If `main` moved
while the release was building, the push is refused and nothing is published; run it again.

**One-time repository setup**
- Actions enabled. The workflows ask for the permissions they need (`contents: write` only in the publish job).
- A GitHub environment named `release`, limited to the `main` branch, holding the signing key and the deploy key (next
  sections). The publish job runs in it.
- Rulesets for `main` and for the `v*` tags (below). They need GitHub Pro, Team or Enterprise for a private repository,
  or a public one.

### Deploy key for pushing to `main`
The publish job pushes the release commit and the tag over SSH with a deploy key that has write access; the rulesets
let deploy keys bypass their rules. Create it once:

```sh
ssh-keygen -t ed25519 -N '' -C "odelic-bridge release" -f /tmp/release_deploy_key
gh repo deploy-key add /tmp/release_deploy_key.pub -R LKay/odelic-bridge --allow-write -t "release workflow"
gh secret set RELEASE_DEPLOY_KEY --env release -R LKay/odelic-bridge < /tmp/release_deploy_key
rm /tmp/release_deploy_key /tmp/release_deploy_key.pub
```

A push with a deploy key starts workflows (one with the workflow token does not), so the release commit message ends
with `[skip ci]`.

### Rulesets
`.github/rulesets/` holds the rules as importable files. `main.json` blocks deleting `main` and force-pushes to it,
requires linear history and signed commits, and requires pull requests that are squash-merged (no approval count, since
there is one maintainer). `release-tags.json` lets only the bypass list create, move or delete `v*` tags. In both,
repository admins and deploy keys may bypass the rules, so that the release workflow can push the release commit and its
tag to `main`. The workflow token (`github-actions[bot]`) cannot be given a bypass, which is why the workflow pushes
with a deploy key (next section).

Apply them with `gh api -X POST repos/LKay/odelic-bridge/rulesets --input .github/rulesets/main.json`, and the same for
`release-tags.json`, or import them in Settings > Rules > Rulesets. Required status checks are not in the file on
purpose: the names of the checks of a reusable workflow are only known after it has run once. When `ci` has run on a
pull request, add them in the ruleset (Require status checks to pass; the checks start with `build /`, for example
`build / Formatting` and `build / Tests (g++)`), after reading the exact names on the pull request page.

### Signing releases
The release workflow signs the release commit and the tag when the `release` environment has the secret `RELEASE_GPG_PRIVATE_KEY`.
GitHub marks a signature **Verified** only if the key is on a GitHub account and the commit's email address is a verified
address of that account. The `github-actions[bot]` user cannot hold a key, so the key carries your own verified address,
and the release commits are shown as yours.

Use a key made for this job, not your personal signing key. The workflow imports it without a passphrase, so it has none,
and anyone who can run workflows in the repository can read the secret. A dedicated key can be revoked on its own.

1. **Create the key in a scratch keyring**, so that it never mixes with your own keys. Use a short path: gpg-agent
   sockets cannot sit in a long one.
   ```sh
   export GNUPGHOME=$(mktemp -d /tmp/gnupg.XXXXXX)
   gpg --batch --pinentry-mode loopback --passphrase '' \
       --quick-generate-key "Your Name <you@example.com>" ed25519 sign 1y
   fpr=$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr/ {print $10; exit}'); echo "$fpr"
   ```
   The address must be a verified email of your GitHub account (Settings > Emails). The key lasts one year; see
   "Renewing" below.
2. **Store the private key as a secret of the `release` environment**, which only `main` may use. The pipe means the
   key never touches a file:
   ```sh
   gh api -X PUT repos/LKay/odelic-bridge/environments/release \
     -F 'deployment_branch_policy[protected_branches]=false' -F 'deployment_branch_policy[custom_branch_policies]=true'
   gh api -X POST repos/LKay/odelic-bridge/environments/release/deployment-branch-policies -f name=main -f type=branch
   gpg --armor --export-secret-keys "$fpr" | gh secret set RELEASE_GPG_PRIVATE_KEY --env release --repo LKay/odelic-bridge
   ```
3. **Add the public key to your GitHub account.** The first time, `gh auth refresh -s write:gpg_key` grants the scope.
   ```sh
   gpg --armor --export "$fpr" > /tmp/release-key.pub.asc
   gh gpg-key add /tmp/release-key.pub.asc --title "odelic-bridge releases"
   ```
4. **Keep the revocation certificate, then delete the scratch keyring.** Copy `$GNUPGHOME/openpgp-revocs.d/$fpr.rev`
   to a password manager or another safe place: it is the only way to revoke the key later. After that the private
   key exists only as the GitHub secret, which cannot be read back.
   ```sh
   rm -rf "$GNUPGHOME" /tmp/release-key.pub.asc && unset GNUPGHOME
   ```
5. **Check it** after the first real release (a dry run does not sign anything). GitHub shows **Verified** next to the
   release commit and the tag. To verify on your machine:
   ```sh
   curl -s https://github.com/<your-user>.gpg | gpg --import
   git fetch --tags && git tag -v v0.1.0 && git verify-commit "v0.1.0^{commit}"
   ```

**Renewing.** Before the key expires, repeat steps 1 to 4 and set the secret again; the new secret replaces the old one.
Let the old key expire or revoke it rather than delete it from GitHub. To revoke, import the saved `.rev` file into a
keyring that holds the public key, export the public key again and add it to GitHub.

**Who can read the secret.** Only jobs that run in the `release` environment, and only on `main`. The environment can
also require a reviewer for every release (Settings > Environments > release).
