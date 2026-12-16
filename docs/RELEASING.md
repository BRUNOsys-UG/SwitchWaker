# CI and release process

The Firmware workflow has two independent modes:

- Pushes and PRs to `main` (except documentation and release-only script changes), or **Run workflow → build**, run host tests and compile the firmware once in ESP-IDF 6.1.1. Successful runs retain the verified `SwitchWaker-ESP32` build artifact according to the repository retention settings.
- A release promotes an existing successful build from `main`. It validates the build run, exact commit, archive checksum, individual file checksums and ESP32 flash layout. It creates release metadata, notes, a GitHub Release and the Pages installer without compiling firmware. The original build identifier remains embedded in the binary; the stable release version is distribution metadata tied to that immutable build.

## Publish from GitHub Actions

1. Open a successful Firmware build and copy its numeric run ID from the Actions URL (not the displayed run number).
2. Open **Actions → Firmware → Run workflow**, select branch `main` and operation `release`.
3. Supply the desired tag (e.g. `v1.0.2`) and build run ID. Run the workflow.

No manual tag is necessary. For a manually dispatched release, the tag points to current `main` only if its tree differs from the selected build exclusively in documentation, release tooling, installer assets, or attribution notices; firmware or project-license changes are rejected. This avoids GitHub's built-in token restriction on tagging an older workflow revision. The installer and release metadata always record the exact build source and original run separately from the release tag commit. A manually pushed stable version tag on a commit containing the promotion workflow promotes an existing successful build of exactly that commit. For an older commit containing the legacy build-on-tag workflow, use the manual release operation instead.

If the matching artifact is missing, expired, failed, or from the wrong commit, the release fails explicitly. It does not silently rebuild or choose a different commit. Run a build manually if needed and then select the successful run for release.

## Repository setup and validation

Settings → Pages → Build and deployment → GitHub Actions; allow `main` and stable `v*` tags in the `github-pages` deployment environment. The repository token needs permission to publish releases and deploy Pages. No PAT or custom runner is required.

Review [NOTICE](../NOTICE), the source attribution, and the [hardware validation checklist](DEVELOPMENT.md#regression-tests-and-hardware-validation) before publishing. Release notes are generated from the [feature description](RELEASE_NOTES.md) at the release tag commit; update that description whenever released functionality changes. The release and installer include the GPL license, attribution and third-party dependency notices.

Publish versions in increasing order; each successful deployment replaces the installer site. Never reuse a release tag for a different build. Rerun a failed deployment job if necessary. The source `web/` directory alone does not include binaries or a manifest; CI generates them. The installer reports unavailable metadata until deployed.
