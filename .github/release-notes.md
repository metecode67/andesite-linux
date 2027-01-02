Andesite is a Linux distribution compiled from upstream source, with a desktop, settings, app store and installer of its own.

**This is an early version.** Use a spare computer, or run it from the USB stick without installing it. The installer erases the whole disk you choose.

## Which file

| File | What it is |
|---|---|
| `andesite-…-x86_64.iso` | The desktop. This is the one most people want |
| `andesite-…-standard-x86_64.iso` | Text mode only, smaller |
| `SHA256SUMS` | To check that a download is complete |
| `andesite-…-sources-….tar`, `andesite-…-sources.txt` | The source code of the software in it |

It needs a 64-bit PC with BIOS or UEFI and 1 GB of memory for text mode or 2 GB for the desktop. Write the ISO to a USB stick with balenaEtcher, or Rufus in DD mode, and start the computer from it. Turn Secure Boot off. More in the [installation guide](https://github.com/metecode67/andesite-linux/blob/main/docs/installation.md).

## Tested automatically in virtual machines before publishing

Starting from a disc and a USB stick, on BIOS and UEFI; both installers; an encrypted disk; first start, login, locking and shutting down; the web browser.

## Reports from real computers

One user reported that 1.0-test1 worked on an [Asus X543MA](https://github.com/metecode67/andesite-linux#tested-computers). They did not say whether they ran it live or installed it, or which features they tried. Other models remain unverified.

If you try Andesite on a computer, you can [file a hardware report](https://github.com/metecode67/andesite-linux/issues/new?template=hardware-report.md). Mark anything you did not try as `Not tested` and leave out serial numbers and network addresses.

## Known limitations

- The screen reader does not speak in the terminal, before the login screen or in braille; Andesite's own programs are in English only.
- No video calls and no copy-protected video in the web browser.
