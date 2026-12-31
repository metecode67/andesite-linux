name=desktop
version=$DISTRO_VERSION
release=3
summary="The complete Andesite desktop"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
# web-browser is andesite-browser, unless another package that provides it (dillo) is installed already.
depends=(andesite-shell pipewire wireplumber alsa-utils mpv web-browser notify-send grim orca)
