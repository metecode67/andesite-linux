# The website

`site/` is the project's page, <https://metecode67.github.io/andesite-linux/>: one HTML file
with its style inside, pictures, icons and a font. It has no scripts, no build step and
nothing from other servers. Everything in it is published as it is.

## Change it

Edit `site/index.html` and look at it on your own computer:

```sh
python3 -m http.server --directory site
```

* **Say only what is true.** The page may promise no more than `README.md` and the documentation
  do. If you change a feature that the page names, change the page too.
* **Keep it small.** In a current browser, the first screen takes less than 75 kB and the whole page
  less than 250 kB. Measure in bytes: the first screen is the HTML, linked CSS, preloaded font,
  icons and the hero picture the browser selects, on a 1920-pixel-wide viewport at 1× and 2× pixel
  density, in light and dark, with AVIF or the WebP fallback; each such choice must stay below
  75,000 bytes. The whole page adds every picture and icon it loads further down (not the social
  preview JPEG, which the page does not load) and must stay below 250,000 bytes. Compress page
  pictures (AVIF, with WebP for older browsers; the social preview in [Pictures](#pictures) is the
  one JPEG exception), give each its `width` and `height`, and load those further down with
  `loading="lazy"`.
* It has to work at a width of 320 pixels, in light and dark, with the keyboard and with a
  screen reader. A picture needs a text that says what it shows.
* When the first finished release is out, rewrite the line under the headline and the start
  of "Get Andesite". Until then both are true with test versions and without.

## Pictures

They show the real desktop programs, built from `main` as in [shell.md](shell.md#test-the-desktop-on-a-development-host),
in a whole `andesite-session` on an invisible display (`WLR_BACKENDS=headless`, scale 2, captured
with `grim`), with the wallpapers of the package `andesite-artwork`. `tests/mock/andesited-mock` stands in for the system service.
Each page picture exists in dark and light. Do not draw or retouch one. `site/img/card.jpg` is the
separate 1200×630 JPEG named by `og:image` in `site/index.html` for link previews; it is not loaded by
the page, has no dark and light pair and must stay a JPEG, so keep it in sync when the page pictures change.
The icons are copies from `src/shell/data/icons`, the logo from `docs/logo`.

`site/fonts/inter.woff2` is Inter 4, the font of the desktop, reduced to the characters that the
page's rendered text uses, with the weights 400 to 700. A new character, such as an accented letter,
needs a new subset.

## Publish it

The workflow [Website](../.github/workflows/website.yml) publishes `site/` when a change to it reaches `main`, and
when it is started by hand. It does nothing until the owner of the repository has
turned Pages on: **Settings, Pages, Source: GitHub Actions**. Turning it on makes the page public. The workflow does not
build or test Andesite, and a test build does not touch the page.
