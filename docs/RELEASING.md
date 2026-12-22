# Releasing

The version is in `VERSION` (`X.Y.Z`). The workflow takes the release notes from the matching `## <version>`
section in `CHANGELOG.MD`.

## GitHub release (recommended)

`.github/workflows/release.yml` runs when a `v*` tag is pushed. It:

1. builds `C4Trainer.exe` with Visual Studio on a Windows runner,
2. packages the Windows zips with `tools/package.ps1`,
3. packages the Linux `.tar.gz` files with `tools/package.sh`,
4. creates the GitHub release for the tag with all four archives and `SHA256SUMS.txt`.

To publish a release:

1. Update `VERSION` and the matching `CHANGELOG.MD` section. Commit and push.
2. Create and push the tag:

   ```bash
   git tag v1.0.0      # v + the contents of VERSION
   git push origin main v1.0.0
   ```

3. Watch the **Release** workflow in GitHub Actions. The build fails if the tag does not match `VERSION`
   (`v` + the file contents).

To test the packaging without publishing, run the **Release** workflow manually from the Actions tab
(`workflow_dispatch`). It uploads the archives as workflow artifacts and skips the release job.

## Local builds

Windows (PowerShell):

```powershell
powershell -ExecutionPolicy Bypass -File trainer\build.ps1
powershell -ExecutionPolicy Bypass -File tools\package.ps1 -NoBuild
```

Linux archives need the Windows-built `trainer/bin/C4Trainer.exe` (build it on Windows or download the
`trainer-exe` workflow artifact):

```bash
bash tools/package.sh
```

The output goes to `dist/`, which is not tracked. The trainer is a Windows program; on Linux both the trainer
and the UE4SS mod run inside the game's Proton prefix.
