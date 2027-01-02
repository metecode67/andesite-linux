#!/bin/bash
# Installs real programs from Debian on an unpacked Andesite and starts them, without booting it.
# As root: tests/debian/trial.sh ROOT. ROOT gets changed; its /srv/repo is an Andesite repository.
set -eu
[ "$(realpath "$1")" != / ] || { echo "ROOT is a system that may break, not this one" >&2; exit 2; }
python3 -c 'import PIL' || { echo "This needs Pillow (Debian: python3-pil) on this computer" >&2; exit 2; }
lists=$(mktemp -d)
trap 'rm -rf "$lists"' EXIT
root=$(realpath "$1") here=$(realpath "$(dirname "$0")")
# shellcheck source=tests/debian/inside.sh
. "$here/inside.sh"
prepare tr_TR.UTF-8
cp "$here/shots.sh" "$root/home/test/"
find "$root" -xdev \( -type f -o -type l \) ! -path '*/var/*' | sort > "$lists/before"

inside root 'time quarry sync
	python3 -c "import sqlite3; d = sqlite3.connect(\"/var/cache/quarry-debian/catalogue.db\"); print(*[d.execute(q).fetchone()[0] for q in (\"SELECT count(DISTINCT name) FROM packages\", \"SELECT count(*) FROM apps\")])"'
inside root "time quarry --yes install ${PROGRAMS:-debian-units debian-gimp debian-libreoffice-writer debian-libreoffice-calc debian-vlc debian-inkscape debian-meld debian-featherpad debian-chromium debian-firefox-esr debian-xterm debian-runtime} > /tmp/install.log 2>&1 || { tail -40 /tmp/install.log; exit 1; }
	grep -vE '\([0-9]+/|^  debian|Schema' /tmp/install.log | tail -25; quarry list | grep -c debian; quarry verify | tail -4"
(
	cd "$root/home/test"
	get() { curl -fsSL -o "$1.AppImage" "https://github.com/$2" && chown 1000:1000 "$1.AppImage"; }
	get joplin laurent22/joplin/releases/download/v3.3.13/Joplin-3.3.13.AppImage &
	get localsend localsend/localsend/releases/download/v1.17.0/LocalSend-1.17.0-linux-x86-64.AppImage &
	get keepassxc keepassxreboot/keepassxc/releases/download/2.7.9/KeePassXC-2.7.9-x86_64.AppImage &
	wait
)
inside test 'echo "Merhaba dünya, ığüşöç" > a.txt; export LANG=tr_TR.UTF-8
	for c in "units --version" "gimp --version" "inkscape --version" "soffice --version" "vlc --version" "firefox-esr --version" "chromium --version" "python3.13 --version"; do
		printf "%s: " "$c"; timeout 30 $c 2>&1 | grep -vie fontconfig -e grep: | sed -n 1p; done
	time units -t "2 km" m; python3.13 -c "import locale,ssl; print(locale.setlocale(locale.LC_ALL,\"\"), ssl.create_default_context().cert_store_stats())"
	timeout 90 soffice --headless --convert-to pdf a.txt 2>&1 | tail -1; ls -l a.pdf
	time for a in *.AppImage; do andesite-appimage add $a; done
	bash shots.sh <<-L
		gimp 25 gimp
		writer 20 soffice --writer
		vlc 8 vlc
		inkscape 15 inkscape
		meld 8 meld
		featherpad 6 featherpad
		chromium 15 chromium --no-first-run about:version
		firefox 20 firefox-esr about:support
		xterm 5 xterm -e "top"
		joplin 20 ~/.local/share/andesite/appimages/joplin/run --no-sandbox
		localsend 8 ~/.local/share/andesite/appimages/localsend/run
		keepassxc 8 ~/.local/share/andesite/appimages/keepassxc/run
	L
	grep -i xwayland labwc.log | tail -3
	andesite-appimage remove joplin; andesite-appimage remove localsend; andesite-appimage remove keepassxc; ls -R .local/share/andesite .local/share/applications'
python3 - "$root/home/test/shots" <<'P'
import base64, io, os, sys
from PIL import Image
names = ["gimp", "writer", "vlc", "inkscape", "meld", "featherpad", "chromium", "firefox", "xterm", "joplin", "localsend", "keepassxc"]
s = Image.new("RGB", (4 * 480, 3 * 270))
for i, n in enumerate(names):
    p = f"{sys.argv[1]}/{n}.png"
    if os.path.exists(p):
        s.paste(Image.open(p).convert("RGB").resize((480, 270)), ((i % 4) * 480, (i // 4) * 270))
b = io.BytesIO()
s.save(b, "JPEG", quality=70)
d = base64.b64encode(b.getvalue()).decode()
for i in range(0, len(d), 4000):
    print("PICTURE", d[i:i + 4000])
P
inside root 'quarry --yes remove --autoremove $(quarry list -e | grep -o "^debian-[^ ]*") > /tmp/remove.log 2>&1 || tail /tmp/remove.log; quarry list | grep -c debian- || true; cat /var/lib/quarry-debian/generated'
rm -f "$root"/tmp/*.log
find "$root" -xdev \( -type f -o -type l \) ! -path '*/var/*' | sort > "$lists/after"
echo "Left behind:"; diff "$lists/before" "$lists/after" | grep -v /home/test | head -20 || true
