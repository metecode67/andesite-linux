# Working on Andesite

Read `docs/ARCHITECTURE.md` first; it defines the recipe format and layout.
`AGENTS.md` has the rules for coding agents, including the performance
priority and how changes are reviewed.

* Sources must come from upstream (or a plain mirror of the upstream tarball)
  and be pinned by sha256. Check the hash against one published by upstream
  where there is one.
* Never copy recipes or patches from another distribution without crediting the
  author in the patch header and checking the licence. Prefer upstream fixes.
* Andesite's own code and scripts are MIT licensed; see `LICENSE`. Keep the
  `license` field of a recipe a valid SPDX expression, for example
  `GPL-2.0-or-later AND LGPL-2.1-or-later`.
* When a package's recipe or its packaged source changes without a newer
  upstream version, raise `release` in `packages/<name>/recipe.sh` above the
  number in `main`. `tools/check-releases origin/main` checks this, and CI runs
  it for pull requests.
* Shell scripts pass `shellcheck -S warning` (recipes excepted).
* Run the checks in [docs/building.md](docs/building.md) that apply to your
  change, and add a test that fails without the fix where possible.
* Do not commit build output or generated build artifacts: build trees, compiled
  objects, downloaded sources, package archives, built images, logs, or private
  keys. Some maintained sources are written by a generator and stay tracked: for
  example, `src/shell/data/icons/generate.py` writes the application SVG icons,
  `src/splash/make-assets.py` writes `src/splash/assets/`, and
  `site/fonts/inter.woff2` is the website's committed font subset. Keep those
  files in git, and when changing a generator or its inputs, regenerate and
  commit its outputs in the same change.
