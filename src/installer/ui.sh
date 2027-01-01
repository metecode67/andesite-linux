# Text dialogs for the installer, in plain bash and ANSI escapes. Every dialog
# is one centred box; the answer is in $REPLY, the status tells how it ended:
# 0 accepted, 1 back (Escape).
# shellcheck shell=bash disable=SC2034

UI_TITLE=${UI_TITLE:-}
UI_STEP='' UI_LINES=24 UI_COLS=80 UI_ON=0

ui_colors() {
	local e=$'\e['
	if [[ $TERM == linux || $TERM == vt* ]]; then
		C_BG="${e}0;37;40m" C_BAR="${e}0;1;37;40m" C_DIM="${e}0;1;30;40m" C_BOX="${e}0;37;40m"
		C_LINE="${e}0;1;30;40m" C_HEAD="${e}0;1;33;40m" C_SEL="${e}0;30;43m" C_KEY="${e}0;33;40m"
		C_FIELD="${e}0;1;37;44m" C_ERR="${e}0;1;31;40m" C_OK="${e}0;32;40m"
	else
		local bg='48;2;20;23;28' box='48;2;28;32;39'
		C_BG="${e}0;38;2;213;219;229;${bg}m" C_BAR="${e}0;1;38;2;213;219;229;${bg}m"
		C_DIM="${e}0;38;2;136;147;166;${box}m" C_BOX="${e}0;38;2;213;219;229;${box}m"
		C_LINE="${e}0;38;2;70;80;98;${box}m" C_HEAD="${e}0;1;38;2;240;136;62;${box}m"
		C_SEL="${e}0;1;38;2;20;23;28;48;2;240;136;62m" C_KEY="${e}0;38;2;136;147;166;${bg}m"
		C_FIELD="${e}0;1;38;2;255;255;255;48;2;44;51;63m" C_ERR="${e}0;1;38;2;229;100;110;${box}m"
		C_OK="${e}0;38;2;143;191;127;${box}m"
	fi
	C_OFF="${e}0m"
}

ui_start() {
	ui_colors
	UI_STTY=$(stty -g 2>/dev/null) || UI_STTY=
	stty -echo -icanon 2>/dev/null
	printf '\e[?25l\e[?7l'
	UI_ON=1
	ui_size
}
ui_stop() {
	((UI_ON)) || return 0
	UI_ON=0
	printf '%s\e[?7h\e[?25h\e[2J\e[H' "$C_OFF"
	[[ -n $UI_STTY ]] && stty "$UI_STTY"
	return 0
}
ui_size() {
	local s
	s=$(stty size 2>/dev/null) || s='24 80'
	UI_LINES=${s% *} UI_COLS=${s#* }
	# A serial line does not know its size.
	((UI_LINES >= 16)) || UI_LINES=24
	((UI_COLS >= 60)) || UI_COLS=80
}
ui_frame() { # the page around the box
	ui_size
	local i pad
	printf '\e[H'
	for ((i = 1; i <= UI_LINES; i++)); do printf '\e[%d;1H%s\e[K' "$i" "$C_BG"; done
	printf '\e[2;3H%s%s' "$C_BAR" "$UI_TITLE"
	pad=$((UI_COLS - ${#UI_STEP} - 2))
	((pad > ${#UI_TITLE} + 4)) && printf '\e[2;%dH%s%s' "$pad" "$C_KEY" "$UI_STEP"
	printf '\e[%d;3H%s%s' $((UI_LINES - 1)) "$C_KEY" "${1-}"
}
ui_box() { # width height title: sets X and Y to the inside
	W=$1 H=$2
	((W > UI_COLS - 4)) && W=$((UI_COLS - 4))
	((H > UI_LINES - 5)) && H=$((UI_LINES - 5))
	X=$(((UI_COLS - W) / 2 + 1)) Y=$(((UI_LINES - H) / 2 + 1))
	local i bar
	printf -v bar '%*s' $((W - 2)) ''
	printf '\e[%d;%dH%s┌%s┐' "$Y" "$X" "$C_LINE" "${bar// /─}"
	for ((i = 1; i < H - 1; i++)); do printf '\e[%d;%dH%s│%s%s%s│' $((Y + i)) "$X" "$C_LINE" "$C_BOX" "$bar" "$C_LINE"; done
	printf '\e[%d;%dH%s└%s┘' $((Y + H - 1)) "$X" "$C_LINE" "${bar// /─}"
	[[ -n $3 ]] && printf '\e[%d;%dH%s %s ' "$Y" $((X + 2)) "$C_HEAD" "$3"
	X=$((X + 3)) Y=$((Y + 2)) W=$((W - 6)) H=$((H - 4))
}
ui_wrap() { # text width: fills the array UI_TEXT
	UI_TEXT=()
	local para
	while IFS= read -r para || [[ -n $para ]]; do
		if [[ -z $para ]]; then UI_TEXT+=(''); continue; fi
		while ((${#para} > $2)); do
			local cut=${para:0:$2+1}
			if [[ $cut == *' '* ]]; then cut=${cut% *}; else cut=${para:0:$2}; fi
			UI_TEXT+=("$cut"); para=${para:${#cut}}; para=${para# }
		done
		UI_TEXT+=("$para")
	done <<<"$1"
}
ui_text() { # row: print UI_TEXT from there
	local i
	for i in "${!UI_TEXT[@]}"; do printf '\e[%d;%dH%s%s' $(($1 + i)) "$X" "$C_BOX" "${UI_TEXT[i]}"; done
}
ui_key() { # sets KEY to a character or a name
	local k rest
	KEY=
	# With no byte to consume, returning to a dialog would redraw it forever.
	if ! IFS= read -rsn1 -d '' k && [[ -z $k ]]; then
		ui_stop
		exit 1
	fi
	case $k in
	$'\e')
		if IFS= read -rsn1 -t 0.05 -d '' rest; then
			if [[ $rest == '[' || $rest == O ]]; then
				local c seq=
				while IFS= read -rsn1 -t 0.05 -d '' c; do seq+=$c; [[ $c == [A-Za-z~] ]] && break; done
				case $seq in
				A) KEY=up ;; B) KEY=down ;; C) KEY=right ;; D) KEY=left ;; H | 1~ | 7~) KEY=home ;;
				F | 4~ | 8~) KEY=end ;; 5~) KEY=pgup ;; 6~) KEY=pgdn ;; 3~) KEY=del ;; Z) KEY=backtab ;; *) KEY=none ;;
				esac
			else KEY=none; fi
		else KEY=esc; fi ;;
	$'\n' | $'\r') KEY=enter ;;
	$'\t') KEY=tab ;;
	$'\x7f' | $'\b') KEY=bs ;;
	$'\x15') KEY=clear ;;
	$'\x03') KEY=esc ;;
	[[:cntrl:]]) KEY=none ;;
	*) KEY=$k ;;
	esac
	return 0
}

# ui_menu [-f] [-d default] title text tag label [tag label]...
# With -f, typing narrows the list down.
ui_menu() {
	local filter=0 def=
	while [[ $1 == -* ]]; do
		case $1 in -f) filter=1; shift ;; -d) def=$2; shift 2 ;; *) break ;; esac
	done
	local title=$1 text=$2; shift 2
	local -a tags=() labels=() show=() folded_labels=() folded_tags=()
	local folded=0
	local wide=${#title} i
	while (($# >= 2)); do
		tags+=("$1"); labels+=("$2"); ((${#2} > wide)) && wide=${#2}; shift 2
	done
	local cur=0 top=0 pat='' redraw=1 rows n indicator
	for i in "${!tags[@]}"; do show+=("$i"); [[ -n $def && ${tags[i]} == "$def" ]] && cur=$i; done
	while :; do
		if ((redraw)); then
			local help='Up/Down: move   Enter: choose   Esc: back'
			((filter)) && help='Type to search   Up/Down: move   Enter: choose   Esc: back'
			ui_frame "$help"
			local w=$((wide + 10)); ((w < 60)) && w=60
			ui_wrap "$text" $(((w > UI_COLS - 4 ? UI_COLS - 4 : w) - 6))
			local th=${#UI_TEXT[@]}
			rows=${#tags[@]}
			((rows > UI_LINES - 12 - th - filter * 2)) && rows=$((UI_LINES - 12 - th - filter * 2))
			((rows < 3)) && rows=3
			ui_box $w $((rows + th + 5 + filter * 2)) "$title"
			ui_text $Y
			redraw=0
		fi
		n=${#show[@]}
		((cur >= n)) && cur=$((n - 1)); ((cur < 0)) && cur=0
		((cur < top)) && top=$cur; ((cur >= top + rows)) && top=$((cur - rows + 1))
		local y=$((Y + th + 1))
		if ((filter)); then
			printf '\e[%d;%dH%sSearch: %s %-*s' $y $X "$C_DIM" "$C_FIELD" $((W - 10)) "${pat}_"
			y=$((y + 2))
		fi
		for ((i = 0; i < rows; i++)); do
			local line='' c=$C_BOX
			if ((top + i < n)); then line=${labels[show[top + i]]}; ((top + i == cur)) && c=$C_SEL; fi
			printf '\e[%d;%dH%s %-*s ' $((y + i)) $X "$c" $((W - 2)) "${line:0:W-2}"
		done
		indicator=
		if ((n > rows)); then indicator="$((cur + 1)) of $n"; fi
		printf '\e[%d;%dH%s%-16s' $((y + rows)) $X "$C_DIM" "$indicator"
		ui_key
		case $KEY in
		up) ((cur > 0)) && cur=$((cur - 1)) ;;
		down | tab) ((cur < n - 1)) && cur=$((cur + 1)) ;;
		pgup) cur=$((cur - rows)) ;;
		pgdn) cur=$((cur + rows)) ;;
		home) cur=0 ;;
		end) cur=$((n - 1)) ;;
		enter) if ((n)); then REPLY=${tags[show[cur]]}; return 0; fi ;;
		esc) return 1 ;;
		none | left | right | del | backtab) ;;
		*)
			if ((filter)); then
				case $KEY in bs) pat=${pat%?} ;; clear) pat= ;; ?) pat+=$KEY ;; esac
				# The best first: the name itself, then what starts with the text.
				local -a start=() rest=()
				local l raw=${pat,,}
				local p=${raw//_/ }
				# The labels and tags are fixed for this invocation. Fold them
				# lazily, so a menu opened without a search needs no cache.
				if ((!folded)); then
					for i in "${!labels[@]}"; do
						l=${labels[i],,}
						folded_labels[i]=${l//_/ }
						folded_tags[i]=${tags[i],,}
					done
					folded=1
				fi
				show=()
				for i in "${!labels[@]}"; do
					l=${folded_labels[i]}
					if [[ -n $raw && ${folded_tags[i]} == "$raw" ]]; then show+=("$i")
					elif [[ $l == "$p"* ]]; then start+=("$i")
					elif [[ $l == *"$p"* ]]; then rest+=("$i"); fi
				done
				show+=("${start[@]}" "${rest[@]}")
				cur=0 top=0
			fi ;;
		esac
	done
}

# ui_input [-p] title text [default]: one line; -p hides it
ui_input() {
	local hide=0
	[[ $1 == -p ]] && { hide=1; shift; }
	local title=$1 text=$2 val=${3-} shown
	ui_frame 'Enter: accept   Esc: back   Ctrl-U: clear'
	ui_wrap "$text" 54
	ui_box 60 $((${#UI_TEXT[@]} + 6)) "$title"
	ui_text $Y
	local y=$((Y + ${#UI_TEXT[@]} + 1))
	while :; do
		if ((hide)); then printf -v shown '%*s' ${#val} ''; shown=${shown// /*}; else shown=$val; fi
		((${#shown} > W - 3)) && shown=${shown: -$((W - 3))}
		printf '\e[%d;%dH%s %-*s' $y $X "$C_FIELD" $((W - 1)) "${shown}_"
		ui_key
		case $KEY in
		enter) REPLY=$val; return 0 ;;
		esc) return 1 ;;
		bs) val=${val%?} ;;
		clear) val= ;;
		?) val+=$KEY ;;
		esac
	done
}
ui_password() { # title text: asks twice
	local first
	while :; do
		ui_input -p "$1" "$2" || return 1
		first=$REPLY
		if [[ -z $first ]]; then ui_msg "$1" "The password is empty."; continue; fi
		ui_input -p "$1" "Type it again to be sure." || return 1
		[[ $REPLY == "$first" ]] && return 0
		ui_msg "$1" "The two passwords are different. Please try again."
	done
}
ui_buttons() { # default(0-based) label...: sets REPLY to the index
	local cur=$1 i x y=$((Y + ${#UI_TEXT[@]} + 1)); shift
	while :; do
		x=$X
		for ((i = 0; i < $#; i++)); do
			local l="  ${*:i+1:1}  " c=$C_FIELD
			((i == cur)) && c=$C_SEL
			printf '\e[%d;%dH%s%s' $y $x "$c" "$l"
			x=$((x + ${#l} + 2))
		done
		ui_key
		case $KEY in
		left | backtab) cur=$(((cur + $# - 1) % $#)) ;;
		right | tab) cur=$(((cur + 1) % $#)) ;;
		enter | ' ') REPLY=$cur; return 0 ;;
		esc) return 1 ;;
		y | Y) (($# == 2)) && { REPLY=0; return 0; } ;;
		n | N) (($# == 2)) && { REPLY=1; return 0; } ;;
		esac
	done
}
ui_msg() { # title text
	ui_frame 'Enter: continue'
	ui_wrap "$2" 58
	ui_box 64 $((${#UI_TEXT[@]} + 6)) "$1"
	ui_text $Y
	ui_buttons 0 OK
	return 0
}
ui_ask_bool() { # [-n] title text [yes label] [no label]: REPLY=yes/no, 1 on Escape
	local def=0
	[[ $1 == -n ]] && { def=1; shift; }
	ui_frame 'Left/Right: move   Enter: choose   Esc: back'
	ui_wrap "$2" 58
	ui_box 64 $((${#UI_TEXT[@]} + 6)) "$1"
	ui_text $Y
	ui_buttons $def "${3:-Yes}" "${4:-No}" || { REPLY=; return 1; }
	if ((REPLY == 0)); then REPLY=yes; else REPLY=no; fi
}
ui_yesno() { # confirmations: both No and Escape decline the action
	ui_ask_bool "$@" && [[ $REPLY == yes ]]
}

# Progress: ui_progress_start title step...; ui_progress index [percent]
ui_progress_start() {
	UI_PTITLE=$1; shift
	UI_PSTEPS=("$@")
	ui_frame "Messages are in /var/log/andesite-install.log"
	ui_box 64 $((${#UI_PSTEPS[@]} + 8)) "$UI_PTITLE"
	ui_progress 0
}
ui_progress() { # step index (steps before it are done) and percent of the whole
	local i mark c total=${#UI_PSTEPS[@]} pct
	pct=${2:-$(($1 * 100 / total))}
	for i in "${!UI_PSTEPS[@]}"; do
		if ((i < $1)); then mark='*' c=$C_OK; elif ((i == $1)); then mark='>' c=$C_HEAD; else mark=' ' c=$C_DIM; fi
		printf '\e[%d;%dH%s %s %-*s' $((Y + i)) $X "$c" "$mark" $((W - 4)) "${UI_PSTEPS[i]}"
	done
	local w=$((W - 6)) f b
	f=$((pct * w / 100)); printf -v b '%*s' "$f" ''
	printf '\e[%d;%dH%s%s%s%*s %s%3d%%' $((Y + total + 1)) $X "$C_SEL" "$b" "$C_FIELD" $((w - f)) '' "$C_BOX" "$pct"
}
