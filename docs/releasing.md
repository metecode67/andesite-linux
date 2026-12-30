# Publishing a release

GitHub builds Andesite from source, tests the images and publishes them. Somebody
with write access to the repository starts it by hand.

## Once: the signing key

Installed systems only accept packages signed with the key that belongs to
`keys/andesite.pub`. Its secret half, the file `andesite.sec`, is not in the
repository.

1. Open **Settings, Secrets and variables, Actions, New repository secret**.
2. Name: `ANDESITE_SIGNING_KEY`. Secret: everything in the file `andesite.sec`.

Keep a copy of the file in a safe place. Whoever has it can sign updates for every
Andesite system, and without it there can be no more updates for them.

## Each time

1. Open **Actions, Build and publish, Run workflow**.
2. Fill in the name of the release, such as `1.0-test1`. Take the tick off *Publish*
   for a trial that publishes nothing; that also works without the signing key.
3. Press **Run workflow**.

| Job | What it does |
|---|---|
| sources | Checks the name and the key, downloads every source archive |
| bootstrap | The cross toolchain and the seed system |
| packages 1 to 6 | The packages, in turns of up to six hours; those with nothing left to do end at once |
| image | Signs the package index, builds the images, starts and installs them in virtual machines |
| publish | Makes the release, and updates the release `packages`, from which installed systems download |

The first run builds everything and takes most of a day. Later ones start from the
packages of the run before, if that was in the last week, and build only what changed.

If a job fails, nothing has been published. Look at its log, and at the logs attached
to the run. When the cause was temporary, such as a server that did not answer, choose
**Re-run failed jobs**: it goes on where it stopped.

The key is only in the steps that check it and that sign the finished packages, not in
the jobs that compile other people's code. Only the last job may write to the repository.

## By hand

`make bootstrap packages repo iso` does the same on a computer of your own, and
`tests/boot/run` tests the image. `tools/mksources DIR` packs the source archives,
which have to be published next to the images.
