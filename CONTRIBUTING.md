# Working on Andesite

Read `docs/ARCHITECTURE.md` first; it defines the recipe format and layout.

* Sources must come from upstream (or a plain mirror of the upstream tarball)
  and be pinned by sha256. Check the hash against one published by upstream
  where there is one.
* Never copy recipes or patches from another distribution without crediting the
  author in the patch header and checking the licence. Prefer upstream fixes.
* Andesite's own code and scripts are MIT licensed; see `LICENSE`. Keep the
  `license` field of a recipe a valid SPDX expression, for example
  `GPL-2.0-or-later AND LGPL-2.1-or-later`.
* Shell scripts pass `shellcheck -S warning` (recipes excepted).
* No generated output in git.
