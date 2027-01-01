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
5. For a nonpublishing trial only, optionally tick `parallel-boot`
   (Experimental trial only; boot and install both profiles on separate
   runners). The default is off, and publishing always uses the serial
   image job. Press **Run workflow**.

A nonpublishing trial never uses the release signing key, even when it is
configured. The image-building job makes a temporary key and rebuilds the package
that carries its public key. An installed system that trusts the official
key will not accept indexes signed by the temporary one.

| Job | What it does |
|---|---|
| sources | Checks the release name and key if publishing, downloads the source archives |
| bootstrap | The cross toolchain and the seed system |
| packages 1 to 8 | The packages, in a chain of up to eight jobs. Each job stops starting new packages after 110 minutes so a long build can finish before its six-hour limit; jobs with nothing left to do end at once |
| image | Default serial path: signs the package index, builds both images, then boots and installs each in virtual machines |
| image_trial | Opt-in parallel trial only: signs one repository, builds both images and records the exact artifact handoff |
| boot_desktop, boot_standard | Opt-in trial only: verify the matching inputs and run the same applicable graphical and text boot/install cases independently |
| trial_verified | Opt-in trial only: requires both successful boot receipts, verifies their original inputs again and saves the verified artifact pair |
| publish | Updates the live release `packages`, from which installed systems download, then uploads the ISO and source assets to the versioned release |

The first run builds everything and takes most of a day. Later ones can start
from cached packages from an earlier run and build what changed.

The experimental parallel trial overlaps the two boot suites on separate
runners; it does not shorten package compilation or omit any boot checks.
For comparison, [serial Test build #16](https://github.com/metecode67/andesite-linux/actions/runs/52966519618)
spent about 36 minutes on the graphical suite and 15 minutes on the text
suite in its first attempt. Parallel execution could overlap that time,
but transferring and rechecking the artifacts and waiting for runners also
take time. End-to-end savings for the experimental path have not yet been
measured on hosted runners.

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

For an experimental parallel trial instead, leave **Publish** unticked
and tick `parallel-boot`; the equivalent CLI command is:

```sh
gh workflow run build.yml --ref main -f publish=false -f parallel-boot=true
```

The new run should be named **Test build**. Check its commit. For a serial
trial, check both **Boot and install** steps in the `image` job
(`Boot and install, the graphical image` and `Boot and install, the text image`). If a package failed and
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

For an opt-in parallel trial, check the `image_trial`, `boot_desktop`,
`boot_standard` and `trial_verified` jobs. The producer's
`unverified-trial-desktop-ATTEMPT`, `unverified-trial-standard-ATTEMPT`
and `unverified-trial-repo-ATTEMPT` artifacts contain the candidate
images and matching signed repository, with the producer's
`trial-manifest.json`. They expire after three days and are **not**
verified downloads, even when the producer succeeds. Each boot job
checks its own image and the same repository and records a successful
receipt only after its boot suite succeeds. Its logs and screenshots are
saved separately as `boot-tests-desktop-ATTEMPT` or
`boot-tests-standard-ATTEMPT` for 14 days.

Both boot jobs must succeed on matching inputs before `trial_verified`
runs. The verifier checks both receipts and all three original artifact
inputs. The final `images` and `repo` artifacts each contain identical
`verification.json` files; after both uploads it writes
`verified-trial-ATTEMPT`, containing `complete.json` with the exact
canonical artifact IDs, archive digests and verification-file digest.
The images and completion record expire after 14 days; the repository
expires after seven. Require a successful verifier job and that completion
record, and use the exact pair it names. See [the build guide](building.md#boot-in-qemu)
for how to identify and reuse a matching pair.

On a failed or canceled parallel trial, the intermediate artifacts may
remain for diagnosis in a disposable VM, but successful assembly or one
successful boot is not verification. A failed rerun may also leave
canonical artifacts from an earlier attempt or only one newly uploaded
artifact. Do not assume the presence of `images` or `repo` proves success.
**Re-run failed jobs** may reuse the earlier successful producer and
one boot job, so their attempt numbers may differ from the verifier's.
The verifier requires the receipts to match the exact same producer.
If required artifacts have expired or receipts are missing or no longer
match, rerun all jobs on the intended commit instead of combining trials.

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
