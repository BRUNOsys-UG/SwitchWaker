# CI and release process

One workflow (`.github/workflows/firmware.yml`) runs host tests and builds using the official ESP-IDF 6.1.1 Docker image on pushes/PRs to `main` (README and docs-only changes are ignored), manual dispatch and version tags. It generates an app-only binary, merged factory binary, SHA-256 checksums, release metadata and ESP Web Tools manifest from the actual build offsets. Tagged stable releases deploy the same build to GitHub Pages and create a GitHub Release. No custom runner or PAT is required.

Repository setup: Settings → Pages → Build and deployment → GitHub Actions; allow stable `v*` tags in the `github-pages` deployment environment. Ensure repository Actions policy permits releases and Pages deployments. Only tag commits reachable from `main` and containing the firmware workflow. A manual run on `main` builds artifacts only; it does not publish releases or deploy Pages. Review [NOTICE](../NOTICE), the source attribution, and the [hardware validation checklist](DEVELOPMENT.md#regression-tests-and-hardware-validation) before publishing. Release notes are generated from the [feature description](RELEASE_NOTES.md) and exact build commit; update that description whenever released functionality changes. The release and installer include the GPL license, prior Apache license and attribution, with a source link for the exact build.

```sh
git switch main
git pull --ff-only
git tag v1.0.2
git push origin v1.0.2
```

Publish versions in increasing order; each successful tagged deployment replaces the installer site. Never reuse a release tag for a different build. Rerun a failed deployment job if necessary. The source `web/` directory alone does not include binaries or a manifest; CI generates them. The installer reports unavailable metadata until deployed.
