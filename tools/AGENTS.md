# Release tools

Use `tools/release.py` to publish Windows builds. A release tag is the version embedded in both
executables, for example `1.0.0` or `1.1.0-beta-online`. Tags without a suffix belong to `stable`.
The full suffix names a channel. Increase the numeric version within each channel. Local CMake and
launcher builds embed `local-<commit>`.

## Publishing and verification

Prepare the game and ReXGlue SDK as described in the project's build instructions. The launcher
needs Roslyn from Visual Studio or Build Tools. Set `AO40_CSC` to use a standalone `csc.exe`.
Use Python 3.9 or later. Authenticate GitHub CLI, then create and push the tag on the clean commit
to release.

```powershell
gh auth login
git tag 1.0.0
git push origin 1.0.0
python tools/release.py release 1.0.0
python tools/release.py verify 1.0.0
```

The tool builds both CPU variants by default. Use `--isa avx1` or `--isa avx2` for one variant and
`--notes-file <path>` for written release notes. It checks the packaged files and executable versions
locally, stages the assets in a draft, and publishes after GitHub reports matching SHA-256 digests.
The archives contain port files and exclude imported Xbox 360 game files.

`python tools/release.py drop <tag>` removes the release and tag. After dropping a release, use a
version greater than the removed version in that channel.

## Launcher testing

Push test tags to a separate GitHub repository. Pass `--repo owner/test-repo` to the release tool
and `--repo=owner/test-repo` to the launcher. Use `AO40_GITHUB_TOKEN` with repository Contents
read access for a private test repository. `--check-update=<file>` writes the catalog status and
selected action. `--pretend-no-avx2` makes an AVX2 machine select AVX1 assets.

Check fresh installation, a higher release in the same channel, an explicit channel change, a
missing installed release, and a partial or rate-limited listing. The launcher verifies and
installs both executables after confirmation. A rollback backs up `Documents\ao40recomp`.
An incomplete lookup may display cached releases. Installation and rollback require a complete lookup.
