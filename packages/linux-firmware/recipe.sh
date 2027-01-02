name=linux-firmware
version=20261224
release=8
summary="Firmware for wireless, Bluetooth, network, sound and storage devices"
url="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git"
license="custom: redistributable, see WHENCE"
sources=("https://cdn.kernel.org/pub/linux/kernel/firmware/linux-firmware-$version.tar.xz")
sha256=("c87e3991a53c78308c1eaa96d2ccf546980593eb09831fdba0a100acde37500c")
depends=()
subpackages=(linux-firmware-amd linux-firmware-intel linux-firmware-nvidia linux-firmware-server)
summary_linux_firmware_amd="Firmware for AMD graphics (amdgpu, radeon)"
summary_linux_firmware_intel="Firmware for Intel graphics (i915, xe) and cameras"
summary_linux_firmware_nvidia="Firmware for NVIDIA graphics (nouveau)"
summary_linux_firmware_server="Firmware for server network and storage adapters"
options=(nostrip)

# Resolve a WHENCE link target relative to the link's path, without touching
# the file system: "intel/ipu3-fw.bin" + "ipu/x.bin" -> "intel/ipu/x.bin".
resolve_link() { # link-path target
	local link=$1 target=$2 path part
	local -a parts=()
	case $target in
		/*) path=${target#/} ;;
		*) if [[ $link == */* ]]; then path="${link%/*}/$target"; else path=$target; fi ;;
	esac
	local IFS=/
	for part in $path; do
		case $part in
			''|.) ;;
			..) if ((${#parts[@]})); then unset 'parts[${#parts[@]}-1]'; fi ;;
			*) parts+=("$part") ;;
		esac
	done
	printf '%s\n' "${parts[*]}"
}

# Which package a file belongs to. Firmware for boards that a PC cannot have
# (Arm and network switch chips) is left out.
class() {
	case $1 in
	amdgpu/*|radeon/*|amdnpu/*) echo amd ;;
	i915/*|xe/*|intel/ipu/*|intel/vsc/*|intel/vpu/*) echo intel ;;
	nvidia/*) echo nvidia ;;
	mellanox/*|liquidio/*|cxgb*|qed/*|bnx2/*|bnx2x/*|bnx2x-*|netronome/*|ql2*|phanfw.bin|ct*fw-*|cbfw-*|myri10ge*|\
	intel/ice/*|intel/qat/*|qat_*|vxge/*|hfi1*|slicoss/*|sxg/*|acenic/*|tehuti/*|qlogic/*|cavium/*|airoha/*|\
	adaptec/*|advansys/*|isci/*) echo server ;;
	# Audio amplifier firmware used by x86 laptops; the other ti/ files are
	# for ARM boards.
	ti/audio/*) echo main ;;
	# Targets of the Intel sensor hub aliases in intel/ish/ on x86 laptops.
	LENOVO/ish/*|dell/ish/*) echo main ;;
	mrvl/prestera/*|mrvl/cpt*|qcom/*|dpaa2/*|ti/*|ti-keystone/*|amlogic/*|arm/*|nxp/*|imx/*|cnm/*|s5p-*|r8a77*|\
	rcar*|meson/*|rockchip/*|powervr/*|ueagle*|inside-secure/*|mediatek/mt8*|mediatek/sof*|mediatek/mt79[0-9]*soc*|\
	mediatek/mt798*|mediatek/mt7996/*|mediatek/mt7988*|mediatek/mt7622*|ath10k/WCN3990/*|ath10k/QCA4019/*|ath11k/IPQ*|ath12k/IPQ*|ath11k/QCN*|\
	ath12k/QCN*|dvb_*|cmmb_*|isdbt_*|tdmb_*|sms1xxx*|usbdux*|as102*|LENOVO/*|dell/*|ti-connectivity/*|amphion/*|morsemicro/*|aic/*) echo skip ;;
	amd-ucode/README|*.asc) echo skip ;;
	*) echo main ;;
	esac
}

package() {
	local fw="$PKG/usr/lib/firmware" kind path target resolved suffix f c work="$SRC/list"
	mkdir -p "$fw"
	: >"$work"
	# WHENCE describes every file: "File: name", "RawFile: name" and
	# "Link: name -> target".
	# Upstream permits extra separator whitespace (not part of either filename).
	sed -n 's/^\(File\|RawFile\|Link\): */\1\t/p' WHENCE | tr -d '"' |
	sed -e 's/\\ / /g' -e '/^Link\t/s/[[:blank:]]\+->[[:blank:]]\+/ -> /' | sort -u |
	while IFS=$'\t' read -r kind path; do
		if [ "$kind" = Link ]; then
			target=${path#* -> } path=${path%% -> *}
			resolved=$(resolve_link "$path" "$target")
			[ "$(class "$resolved")" != skip ] || continue
		fi
		c=$(class "$path")
		[ "$c" != skip ] || continue
		[ "$kind" = Link ] || [ -f "$path" ] || continue
		mkdir -p "$fw/$(dirname "$path")"
		case $kind in
		Link)	# Only the payload files are compressed, not their directories.
			suffix=.zst
			[ ! -d "$resolved" ] || suffix=
			ln -sf "$target$suffix" "$fw/$path$suffix" ;;
		RawFile) install -m 644 "$path" "$fw/$path" ;;
		File)	case $path in
			amd-ucode/*) install -m 644 "$path" "$fw/$path" ;;
			*) printf '%s\0' "$path" >>"$work" ;;
			esac ;;
		esac
	done
	# The kernel reads zstd-compressed firmware.
	xargs -0 -P "$JOBS" -n 20 sh -ec 'fw=$1; shift; for f; do zstd -q -19 "$f" -o "$fw/$f.zst"; done' sh "$fw" <"$work"
	# Drop links to files that were left out.
	find "$fw" -xtype l -delete
	find "$fw" -xtype l -delete
	find "$fw" -type d -empty -delete
	install -Dm 644 -t "$PKG/usr/share/licenses/linux-firmware" WHENCE LICENSE LICENSES/*
}

move() { # package class
	local f p c target from="$PKG/usr/lib/firmware" to="$SUBPKG/usr/lib/firmware"
	(cd "$from" && find . ! -type d) | while IFS= read -r f; do
		p=${f#./}
		if [ -L "$from/$p" ]; then
			target=$(readlink "$from/$p") || continue
			c=$(class "$(resolve_link "${p%.zst}" "${target%.zst}")")
		else
			c=$(class "${p%.zst}")
		fi
		[ "$c" = "$1" ] || continue
		mkdir -p "$to/$(dirname "$p")"
		mv "$from/$p" "$to/$p"
	done
	find "$from" -type d -empty -delete
	mkdir -p "$SUBPKG/usr/share/licenses"
	ln -s linux-firmware "$SUBPKG/usr/share/licenses/linux-firmware-$1"
}
depends_linux_firmware_amd=(linux-firmware)
depends_linux_firmware_intel=(linux-firmware)
depends_linux_firmware_nvidia=(linux-firmware)
depends_linux_firmware_server=(linux-firmware)
package_linux_firmware_amd() { move amd; }
package_linux_firmware_intel() { move intel; }
package_linux_firmware_nvidia() { move nvidia; }
package_linux_firmware_server() { move server; }
