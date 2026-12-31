# Native applications from other distributions

Experimental, x86-64 only. This feature is optional. The drafts have to
land together and the optional package has to be available from Quarry.

**These applications have your normal desktop permissions.** They can
read, change, delete and send your files, use the network, access devices
you can access and talk to your session bus. There is no isolation. A
repository signature authenticates the source. It cannot establish that a
program is safe. AppImages and executable downloads have no such guarantee.

## Using Software

1. Choose **Other Distributions** in Software and confirm **Enable**.
   Quarry installs `andesite-cross`. Its companion window downloads the
   Debian trixie runtime (libc6 and dependencies) into your account.
2. Choose **Debian trixie** or **Ubuntu noble** and search by package name,
   for example `htop`. Review the origin and version before choosing Install.
   Only amd64 and architecture-independent packages in main are indexed.
3. Look for **Htop (Debian)** in Start. In a terminal run
   `andesite-cross run debian htop`, or `~/.local/bin/debian-htop`.
   A new login shell picks up that directory if it did not exist before.
   The prefix keeps the native command available. The exporter also
   looks for a command matching the requested package in its own
   dependencies, such as vlc in vlc-bin. Start entries require a
   supported desktop file. A package can have no desktop file at all.
4. In the same window select **Installed**. **Update** refreshes the
   signed catalogues and the shared tree for the selected distribution.
   **Remove** is offline. It keeps shared dependencies until their last
   user is removed. Remove all requests, including the initial Debian
   runtime, before uninstalling the optional tools with Quarry.

Run a trusted downloaded glibc executable directly after granting it
execute permission. The default runtime is Debian. Install additional
libraries there if the loader reports them missing. The kernel bridge
handles the standard x86-64 glibc interpreter path only. It refuses
privileged launches. It cannot provide missing CPU instructions or
translate other architectures.

Double-click a type 2 x86-64 AppImage in Files. The existing MIME database
recognises `application/vnd.appimage`. The handler defaults to Cancel and
warns on every open, so replacing a file cannot inherit an earlier approval.
It extracts to private temporary space without FUSE. For AppRun.env
launchers it points the interpreter in the extracted AppRun at the private
loader so that /proc/self/exe names the launcher. The original image stays
unchanged. A program which forks and exits before its helpers finish can
outlive its extraction. Directly executing an image outside Files bypasses
this handler.

## Trust, updates and files

* A temporary catalogue uses a SHA-256 and size pinned Debian gpgv-static
  and Debian/Ubuntu archive keyrings. The pins came from the signed Debian
  trixie index. They must be refreshed from authenticated indexes if
  upstream removes those exact packages. There is no insecure fallback.
  Each source needs an authenticated InRelease, matching origin, codename
  and suite, valid dates and a SHA-256 chain through Packages.xz to each
  package. Both security archives are mandatory. Use a correct system clock.
* One worker owns a temporary SQLite index for one origin, reused for up
  to ten minutes. An update always fetches new metadata. Installation
  downloads at most four archives concurrently. Close the window to drop
  its index. Space is needed for downloads, the new tree and the old tree
  until the switch. Unchanged files use hard links.
* The resolver handles Depends, Pre-Depends, alternatives, versions and
  providers. It does not implement all APT policy, backtracking, Replaces,
  Conflicts, recommendations, diversions or triggers. Overlapping files stop
  the transaction. Only data archives are unpacked. Foreign maintainer
  scripts never run. No file from a foreign package installs in system
  directories. Only the native optional package supplies the interpreter
  bridge in /usr/lib.
* Requests for known init packages or a program shipping system units or
  init scripts are refused. Units installed as dependency data stay inert.
  There is no systemd manager, activation or translation to dinit. Programs
  requiring those services or generated post-install state can fail.
  For Debian LibreOffice the packager supplies a default registry that
  normally gets copied by a maintainer script. Where the exact packaged
  link is broken and its target is absent, the installer links that
  default inside the new private tree. It never writes to the host's /etc.
* A locked, private generation under
  `$XDG_DATA_HOME/andesite-cross/DISTRO` (default `~/.local/share` for
  XDG_DATA_HOME) holds the files and their owners. One rename switches the
  active generation. If the installer exits unexpectedly, open **Installed**
  for that distribution. Software collects abandoned staging trees and
  repairs managed launcher links offline. It leaves new user files at
  those paths alone. Close running apps before changes since their
  paths may disappear. Power-loss durability has not been established.
* Removal cleans managed files, command links and desktop entries. It
  deliberately leaves documents, settings, caches and other files created
  by applications in the user's home. There is no safe way to identify
  all of those as disposable.

## Desktop boundaries

The launcher shares home, Wayland, D-Bus, the user's locale and desktop
environment. It adds package data after native XDG data, points at the
system CA bundle and font configuration, and supplies private Qt, VLC,
Mesa, GIO and locale search paths when available. Programs can still use
fixed /usr or /etc paths. Successful linking does not guarantee a matching
graphics driver, sound client, generated locale, theme or portal. GUI
programs with complex Exec fields are left out of Start. No file
associations are imported from foreign desktop entries.

If a program linked to X11 has no display, a library-name heuristic can
start rootful Xwayland for that invocation. For a missed case first install
`xwayland` from the same distribution, then try
`andesite-cross run-x11 debian xterm`. The server requests a private
cookie, no TCP and a dynamic display number. It is stopped when the client
exits. Rootful Xwayland cannot provide the same window management as
integrated rootless X11. There is no always-running X server.

## Constraints

Andesite's musl installs `/usr/lib/ld-musl-x86_64.so.1`. The kernel
looks for the interpreter named in an ELF file before it starts the
program. `/lib64` links to `usr/lib`, where the usual x86-64 glibc loader
is missing. Both labwc and wlroots disable Xwayland. A working library
lookup alone cannot provide an X server.

The [Bedrock path model](https://bedrocklinux.org/0.7/concepts-and-terminology.html)
suggests three roles. Keep libraries and package data local to their
distribution. Share home, devices, sockets and host identity globally.
Provide cross-distribution access through explicit command and desktop
entries. [Bedrock userland](https://github.com/bedrocklinux/bedrocklinux-userland)
uses GPL-2.0. Andesite's own code is MIT. Use the ideas only and write
the implementation independently.

## Launch experiment and choice

Use a mix. Keep one private dependency tree per distribution per user.
Launch with that tree's interpreter and explicit library paths, and export
selected names to Start and the terminal. Use the host kernel and session
directly. No mount, guest init, namespace, or second operating system.

I checked the 1.0-test1 ISO against the release SHA-256 and extracted its
SquashFS. I verified Debian trixie's InRelease, the amd64 main Packages.xz
digest and each package digest. Extract git, htop, jq, libc6, libgcc-s1,
libpcre2-8-0, zlib1g, libncursesw6, libtinfo6, libjq1 and libonig5 into
one sample directory without scripts. Run
`python3 tests/cross/compare.py ISO_ROOT SAMPLE`. It starts the ISO's
musl loader and env on the host, rejects libraries outside the sample,
then times 20 warm --version calls after one warmup. Medians in ms on
this x86-64 worker follow.

| Lookup prototype | git | htop | jq | Executables and loaded libraries |
| --- | ---: | ---: | ---: | ---: |
| Local tree | 2.898 | 2.099 | 2.037 | 9,984,472 bytes |
| Common libraries and binaries in a flat staging directory | 2.588 | 2.019 | 1.997 | 9,984,472 bytes |
| Local tree with shared command links and session paths | 1.500 | 2.124 | 1.540 | 9,984,472 bytes |

All three managed 3/3. These are lookup prototypes on one distribution,
without a full path translator or the production dispatcher. The small
timing differences do not establish a speed advantage. The byte count
excludes data, directory entries, links and package metadata. A second
tree duplicates libraries. A flat install already collides with the ISO's
libz.so.1, libgcc_s.so.1, libncursesw.so.6 and libpcre2-8.so.0. Resolving
those globally on every upgrade risks breaking native apps. Complete local
path views could fix hard-coded /usr paths but need privileged setup or
filesystem interposition. Accept that some programs with fixed paths fail
in exchange for unprivileged installation and no work at login.

## Evidence from this series

Tests used the files from the 1.0-test1 live ISO with SHA-256
`f87909c642051796b10b3af4feaa346984f0c2c06559a220ab81d848dfab311c`.
The worker kernel was already running Linux. Its policy rejected AF_UNIX
socket creation, including an isolated attempt to start the ISO's labwc
headless with pixman. There was no booted Andesite session. No virtual
machine, container or emulator was used.

The staged Software backend ran under the ISO's Python 3.15.3 and musl.
For Debian and Ubuntu, it searched, installed htop, validated the exported
desktop file, launched both the exported command and dispatcher, updated
to the same version and removed the package. Both trees and their exported
links were gone afterwards. This used the backend directly. Separately,
the [Software desktop test](https://github.com/metecode67/andesite-linux/pull/249/checks)
opened the opt-in dialog on labwc and chose Cancel. The enable and
password flow, Start and Files clicks still need an end-to-end test.

The other installs used the package engine with a temporary cache of
payloads checked against the authenticated indexes. The combined Debian
tree reached 623 packages and about 1.5 GiB, including extra test libraries.
The startup loader lists for the seven Debian probes below resolved to
the private tree. To test kernel dispatch without installing anything on
the worker, private copies of six of those binaries had their interpreter
path pointed to the test bridge. A fixture invoked the ISO's Python with
the checkout's dispatcher. LibreOffice used the explicit loader instead.

| Program | Observed result |
| --- | --- |
| Debian git 2.47.3 | Version and rev-parse passed. In a temporary repository, init, add and show :hello.txt returned the staged contents. Network and credential helpers untested. |
| Debian htop 3.4.1 and Ubuntu htop 3.3.0 | Both version probes passed. Debian drew the terminal UI and exited 0 on q. |
| GIMP 3.0.4 | Version passed. The graphical binary needed a display even in batch mode. GIMP Console and Script-Fu created a 91×53 image, reported those dimensions and deleted it. The batch exited 0 with a GLib assertion and font warnings. |
| VLC 3.0.24 | Version and dummy quit passed. The WAV demuxer and raw audio decoder reached EOF on a one-second silent file with dummy output. D-Bus and global hotkeys failed. Audible playback untested. |
| LibreOffice 26.8.3.1 | The missing registry caused a UNO exception. With the packaged default, a clean 295-package install and refresh passed --version and --help. Seven desktop entries validated and removal cleaned the tree and links. Headless text-to-PDF conversion exited 1 without a PDF. Editing untested. |
| QTerminal 2.1.0 (Qt 6) | Version passed and offscreen -e /usr/bin/true exited 0 with D-Bus and translation warnings. |
| XTerm 398 (X11) | -version passed. Launch selected Xwayland 24.1.6, which could not open a local socket. |
| Neovim 0.13.0 AppImage | Extraction and AppRun --version passed using ISO Bash and the fixture interpreter path in the temporary nvim. |
| appimagetool build 370 AppImage | Extraction and AppRun --version passed using ISO Bash. |
| LocalSend 1.19.1 AppImage | Reproduced missing AppRun.env. The private interpreter fix reached GTK, then display connection failed. |
| Joplin 3.7.27 (Electron AppImage) | Direct payload failed to locate ICU data. A separate path experiment got as far as a denied bus socket. No successful Electron launch. |

The GIMP Console probe used the private loader and a temporary plug-in
directory with a copy of Script-Fu pointed at the test interpreter bridge.
This kept the child process on the same Debian runtime. The graphical
editor still needs a session test.

Font choices differed even with the same ISO font files and configuration.
With `FONTCONFIG_SYSROOT` pointing at a temporary copy of the layout,
Andesite Fontconfig 2.18.4 chose WenQuanYi Micro Hei for `fc-match sans`.
Debian 2.15.0 chose JetBrains Mono and warned about unsupported constants.
Both selected JetBrains Mono for monospace and Noto Color Emoji for emoji.
Check the configuration against the older library before promising matching
font preferences.

The AppImage downloads matched upstream GitHub asset digests for these
tests. There is no AppImage signature verification in the handler. Never
disable an application's sandbox to make it start.

### Repeating the checks

Run from the checkout as an ordinary user.

```sh
for f in tests/tools/test_cross_*.py; do python3 -B "$f" || exit 1; done
make lint test-tools
tools/buildall --dry-run
```

With the optional package installed, `python3 -B tests/cross/roundtrip.py`
uses a temporary home and the live archives. The test above redirected
the absolute tool paths in that test to the extracted ISO and staged
package. A modified real Debian InRelease failed verification (exit 1).
Tests also cover a version 1 to 2 update, downgrade refusal, missing
digests, reused service packages, shared dependencies, hostile paths
and file conflicts. In a temporary home with Debian htop a child process
exited after publishing only the terminal link, then another exited just
after removing the active tree pointer. Opening Installed restored the
desktop link in the first case and cleaned the tree and links in the second.

`python3 -B tests/cross/upgrade.py` needs two zstd revisions in the
live signed Debian catalogues. In a temporary home it selects the older
record only for the initial install and never executes it. Software's
update path fetched fresh catalogues and moved from 1.5.7+dfsg-1 to
1.5.7+dfsg-1+deb13u1. The executable changed, the old generation was
gone, a compression and decompression round trip succeeded with the new
binary, and offline removal cleaned up the package tree and command.

### Cost and remaining tests

With the feature absent there are zero extra dinit units, login commands
or desktop dependencies. The before and after plans from
`tools/buildall --dry-run desktop` each had 206 build steps. Only the shell
and browser release numbers changed. The optional package was absent.
Run `python3 tests/cross/offline.py ISO_ROOT BEFORE AFTER`
with the two Software binaries. The offline service check used two copies
of the same ISO service graph with paths redirected to the extraction.
The table shows medians in milliseconds, each from 30 alternating warm
trials. Software --help used the original and patched binaries compiled
against the ISO libraries.

| Run | dinit-check before | dinit-check after | Software before | Software after |
| --- | ---: | ---: | ---: | ---: |
| 1 | 8.662 | 9.125 | 15.050 | 13.893 |
| 2 | 14.896 | 13.974 | 19.111 | 22.963 |
| 3 | 11.655 | 11.526 | 18.572 | 16.230 |
| 4 | 19.328 | 18.312 | 17.990 | 18.783 |

The differences changed direction between runs. These results measure
validation and process startup only. **Kernel to login has not been
timed** and the comparison cannot establish boot-time parity.

Twenty alternating warm --version medians through the general test
dispatcher compared with generated launchers using ISO sh were 79.362
and 4.731 ms for git, 72.758 and 4.451 ms for htop, and 82.434 and
6.773 ms for jq. Check arbitrary binaries separately because they still
use the general dispatcher. The wrapper optimisation applies only to
apparently simple ELF commands.

For a large selection, run
`python3 -B tests/cross/prepare.py BEFORE AFTER DEBIAN_CURRENT`, passing
two source trees and the installed Debian current directory. Filtering
paths before making launcher objects reduced the median time to prepare
exports from 577.382 to 106.267 ms on 23,493 files across 623 packages
(ten alternating warm samples). This step runs during package changes.

Before enabling this for general use, test two physical boots with the
same hardware and image settings, repeat the Software round trip through
its actual UI, and verify clipboard, files, themes, fonts, locale, sound,
GPU acceleration, certificates, default handlers, D-Bus and Xwayland.
Resolve the LibreOffice conversion and Electron launch failures.
No release or image build was requested by this series.
