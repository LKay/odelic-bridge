<!-- The title is a Conventional Commit (`type(scope): summary`); it decides the next release version. See AGENTS.md. -->

## What and why


## How it was checked

Say which stages were done; a build is not a hardware check.

- [ ] Host tests: `make test`
- [ ] Formatting: clang-format 18 on the changed C++
- [ ] Built for every firmware, if shared code changed: `make build BOARD=<board> FLAVOR=<matter|mqtt|zigbee>`
- [ ] Flashed to a board (which, and which firmware):
- [ ] Hub checked (which hub or coordinator):
- [ ] Fixture checked (which, and what you saw):

## Before merging

- [ ] `main/settings.h` layout unchanged (or marked `!` / `BREAKING CHANGE:` and explained above)
- [ ] README or `CONTRIBUTING.md` updated if behaviour or commands changed
- [ ] No credentials, lighting IDs, captures or flash backups in the diff
- [ ] `version.txt` and `CHANGELOG.md` untouched (the release workflow writes them)
