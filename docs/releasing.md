# Publishing a release

GitHub builds Andesite from source, tests the images and publishes them. Only
the repository owner publishes releases or changes the signing key; see
[AGENTS.md](../AGENTS.md). A publishing run is started by hand.

## Once: the signing key

Installed systems verify the official package index with the public key in
`keys/andesite.pub` and check the package files against that index. The secret
half of the key, `keys/andesite.sec`, is not in the repository.

1. Open **Settings, Secrets and variables, Actions, New repository secret**.
2. Name: `ANDESITE_SIGNING_KEY`. Secret: everything in the file `keys/andesite.sec`.

For a publishing run, the workflow checks the secret against `keys/andesite.pub` with
`.github/scripts/check-key.sh` before downloading sources. A missing secret or a
different key stops the run.

Keep a copy of the file in a safe place. Whoever has it can sign updates for every
Andesite system, and without it there can be no more updates for them.

## Each time

1. Before a new release, update `.github/release-notes.md`. The publish job uses
   it as the release notes when it creates the GitHub release. Notes on an
   existing draft release are not replaced (see below).
2. Open **Actions, Build and publish, Run workflow** and select the intended
   branch.
3. If publishing, fill in the release name, such as `1.0-test2`. It must be a
   valid Git tag that starts with a digit, contains only letters, digits, dots
   and dashes, and does not already exist. This names the GitHub release and
   tag; the version inside the images and in the asset filenames comes from
   `DISTRO_VERSION` in `distro.conf`.
4. *Publish* is off by default: leave it unticked for a trial that publishes
   nothing, or tick it explicitly to publish. Leave *Test version* ticked to
   publish a prerelease rather than mark it as the latest release. A published
   test version **also updates the live package repository**.
5. Press **Run workflow**.

A nonpublishing trial never uses the release signing key, even when it is
configured. The image job makes a temporary key and rebuilds the package
that carries its public key. An installed system that trusts the official
key will not accept indexes signed by the temporary one.

| Job | What it does |
|---|---|
| sources | Checks the release name and key if publishing, downloads the source archives |
| bootstrap | The cross toolchain and the seed system |
| packages 1 to 8 | The packages, in a chain of up to eight jobs. Each job stops starting new packages after 110 minutes so a long build can finish before its six-hour limit; jobs with nothing left to do end at once |
| image | Signs the package index, builds the standard and desktop images, starts and installs them in virtual machines |
| publish | Updates the live release `packages`, from which installed systems download, then uploads the ISO and source assets to the versioned release |

The first run builds everything and takes most of a day. Later ones can start
from cached packages from an earlier run and build what changed.

## If a run fails

If a job before `publish` fails, the workflow has not started publishing.

When `tools/buildall` returns 3, it has stopped starting packages for this
turn. The next turn can continue; this is not a build error. For a failed
package step, read the first build error in its log or the `logs-PART-ATTEMPT`
artifact. The workflow tries to save completed packages even on failure.
Look for a successful cache save, then check the next run's package-cache
restore log to see what it actually reused.

If the failure was temporary and you want the same commit and publish
setting, choose **Re-run failed jobs** while the required caches and
artifacts are still available. [A rerun uses the original commit](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/re-run-workflows-and-jobs);
it won't pick up a fix that has since merged.

To test a fix on `main`, the owner or the reviewer they asked first checks
**Actions → Build and publish** for a test already running on that commit. If
there isn't one, they start **Run workflow** on `main` with **Publish**
left unticked (the default). From a checkout of the intended repository, the
equivalent GitHub CLI command is:

```sh
gh workflow run build.yml --ref main -f publish=false
```

The new run should be named **Test build**. Check its commit and both
**Boot and install** steps in the `image` job (`Boot and install, the graphical
image` and `Boot and install, the text image`). If a package failed and
`image` was skipped, neither ISO has been boot-tested by that run. When the
boot steps run, their logs and screenshots are collected under `desktop/`
and `standard/` in the `boot-tests-ATTEMPT` artifact. If the desktop boot fails,
look for `boot-tests-desktop-failed-ATTEMPT` while the text tests are still running;
this early artifact contains only desktop diagnostics. A successful `image` job
also uploads the `images` artifact (both ISO files and their `.sha256` checksum
files) and `repo` (the signed package repository). A test build skips the
`publish` job, so it creates no release or tag and does not update the package
repository. If both trial images were built but a boot test failed, the
workflow also keeps the ISOs in `unverified-images-ATTEMPT` for three days for
debugging in a disposable VM. They have not passed all boot tests and are not
release assets; the workflow remains failed.

A failure **in** `publish` is different. The script updates the `packages`
release first: it uploads new package files, replaces its index and signature,
and attempts to remove obsolete packages. Only then does it handle the versioned
release. If a release named `$VERSION` does not exist, it creates one as a draft
with the notes from `.github/release-notes.md`, uploads `SHA256SUMS`, both ISOs
and the source packs, and marks it public (or prerelease) after the uploads
finish. If a draft with that name already exists, it reuses it, replaces files
of the same names, leaves its title and notes unchanged, and updates its target
commit to the tested commit when it makes the draft public. A failed publish job
therefore does not mean that the public package repository was left unchanged.
It may have been partly updated.

Check the publish log, the `packages` release and the versioned release. Verify
the package repository's index/signature pair and its referenced package assets
before declaring the repository healthy. If uploads failed temporarily and no
newer run has published packages in the meantime, rerun the failed publish job
in the original workflow run to reuse its image and repository artifacts. Do not
rerun an older publication over newer packages, or start a new release with the
same tag; the initial name check rejects an existing tag. Confirm success of the
publish job and the versioned release's final state before announcing it.

The official secret key is provided only to the key-checking and image-building
steps, not to the jobs that compile the packages. Only the last job may write to
the repository.

## Experimental LLVM preference for trials

In **Run workflow**, leave **Publish** unticked and optionally tick
`prefer-llvm` (Experimental trial only; prefer LLVM when ready during the
self-host pass). It is off by default and ignored when **Publish** is
ticked. The equivalent CLI command is:

```sh
gh workflow run build.yml --ref main -f publish=false -f prefer-llvm=true
```

After the usual base-devel pass, this asks the self-host pass to try
LLVM first among eligible pending recipes. It does not add targets, request
a rebuild of an otherwise current LLVM package, bypass dependencies or
change the dry-run plan, load limits, time limits, package checks or boot
tests. It is a scheduling preference, not a measured speed improvement.

Compare only runs of the same source commit with equivalent restored cache
states. Record seed-cache hits or misses, package-cache restore keys and the
recipes actually rebuilt. Record queue delays separately from elapsed source,
bootstrap, package and image jobs, and include the final test result.
Different cache states can dominate build time; a run that reaches image
assembly sooner has not necessarily produced a verified ISO.

## By hand

On a trusted build host with the dependencies installed, use the matching
`keys/andesite.sec` for an official release. For a local trial without that
key, use a separate fork or test checkout with its own key as described in
[packaging.md](packaging.md#signing), or run the workflow with *Publish*
unticked. Do not replace the official public key in a release checkout.

With the default build directory, run these stages in order. The second
command also rebuilds packages that the bootstrap seed built:

```sh
sudo make bootstrap &&
sudo tools/buildall --self-host &&
sudo make repo &&
sudo image/build --profile standard &&
sudo image/build --profile desktop
```

Once the builds succeed, run the same boot checks as CI from the repository
root. Move any old `build/test/boot` and `build/test/boot-results` directories
aside first so their evidence isn't mixed with this run. This tests both
profiles even if one fails, keeps their logs and screenshots separate, and
only packs the sources if both pass:

```sh
(
  failed=0
  for profile in desktop standard; do
    sudo .github/scripts/boot-image.sh "$profile" || failed=1
  done
  exit "$failed"
) && sudo tools/mksources build/release
```

These commands build and test locally; they do not publish the repository or
release. The source packs are written to `build/release`.
