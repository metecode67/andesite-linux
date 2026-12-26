name=desktop
version=$DISTRO_VERSION
release=1
summary="The complete Andesite desktop"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
# Change dillo to web-browser once andesite-browser is in the repository: that name is provided by both, and
# quarry takes the first in the alphabet.
depends=(andesite-shell pipewire wireplumber alsa-utils mpv dillo notify-send grim)
