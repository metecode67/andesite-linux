---
name: Foreign application report
about: Report what worked or failed for an optional Debian package or downloaded application
title: "[Foreign app] "
---

Partial results and failures are useful. Report only tests you actually ran.
See [programs from other distributions](https://github.com/metecode67/andesite-linux/blob/main/docs/foreign.md)
for what is supported. A window opening or a successful version probe is not
proof that the application works.

## System and application

- Andesite release/ISO checksum or source commit:
- Session (normally booted live desktop / installed desktop / text / unpacked test root):
- Physical computer or VM; CPU/architecture, RAM and graphics (if relevant):
- Application name, upstream version and package architecture, if known:
- Source (configured distribution and release / local .deb / AppImage / downloaded ELF):
- Package name and installed version (including companion packages, if relevant):
- Install and launch method (Software, Start, file manager or terminal):
- Relevant application backend (Wayland/X11, renderer or decoder, if observed):

## Steps and results

Use synthetic or sample data, not your own documents. For a new compatibility
test, use a disposable Andesite VM with matching build packages and normal
signature checks; run applications as the regular user. Do not run untrusted
downloads, change trust or sandbox settings, or use an administrator account
just to make a program run. Do not test removal on your everyday installation
just to complete this report.

Replace `Not tested` with `Works`, `Partly works`, `Fails` or `Not applicable`
and describe the exact operation you checked.

| Stage | Result | What you checked or error |
| --- | --- | --- |
| Package discovery, dependencies and installation | Not tested | |
| Start the intended application (record actual window or CLI result) | Not tested | |
| Complete one representative task (e.g. open and save a sample file) | Not tested | |
| Close and start again; check the same task | Not tested | |
| Audio, graphics, clipboard or file dialogs, when relevant | Not tested | |
| Normal update through the catalogue, if offered | Not tested | |
| Removal through Software or the package manager, if tested | Not tested | |

What did you expect to happen? What happened instead? Include the shortest
reproduction steps and any relevant, redacted error message. Keep rootless
fixture tests and [unpacked-root smoke tests](https://github.com/metecode67/andesite-linux/blob/main/docs/foreign.md#tests)
separate from results in a normally booted desktop. VM success is not evidence
of physical GPU performance. For timing comparisons use the
[performance guide](https://github.com/metecode67/andesite-linux/blob/main/tests/perf/README.md#report-a-comparison).

This is a public issue. Do not include private download URLs, personal files,
full logs, keys, credentials, usernames, hostnames or addresses. No new download
or privileged operation is required to report an existing result.
