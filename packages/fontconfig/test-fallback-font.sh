# Match a real face with only the default proportional font package available.
# fc-match can succeed and print nothing when no font is installed.
set -eu
matcher=$1
fontdir=$2
work=$(mktemp -d)
trap 'rm -rf "$work"' 0
ln -s "$fontdir" "$work/faces"
cat > "$work/fonts.conf" <<'EOF'
<fontconfig>
  <dir prefix="relative">faces</dir>
  <cachedir prefix="xdg">fontconfig</cachedir>
</fontconfig>
EOF
family=$(FONTCONFIG_FILE="$work/fonts.conf" XDG_CACHE_HOME="$work/cache" \
    "$matcher" -f '%{family[0]}' 'sans-serif:lang=en')
if [ "$family" != 'Inter Variable' ]; then
    printf 'Expected Inter Variable from %s, got %s\n' "$fontdir" "${family:-no font}" >&2
    exit 1
fi
