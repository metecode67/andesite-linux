# bash completion for quarry
_quarry() {
	local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD - 1]} cmd='' w
	COMPREPLY=()
	case $prev in
	--root | --repo | --repo-dir | --key) mapfile -t COMPREPLY < <(compgen -f -- "$cur"); return ;;
	esac
	for w in "${COMP_WORDS[@]:1:COMP_CWORD-1}"; do
		[[ $w == [a-z]* ]] && { cmd=$w; break; }
	done
	if [[ $cur == -* ]]; then
		mapfile -t COMPREPLY < <(compgen -W "--yes --quiet --root --repo --repo-dir --key --allow-unsigned --no-scripts --no-refresh
			--no-sync --reinstall --overwrite --cascade --autoremove --dry-run --porcelain --download-only --help --version" -- "$cur")
		return
	fi
	case $cmd in
	'') mapfile -t COMPREPLY < <(compgen -W "install remove upgrade autoremove sync search provides info list files owner verify mark clean" -- "$cur") ;;
	install) mapfile -t COMPREPLY < <(compgen -W "$(quarry list -r 2>/dev/null | cut -d' ' -f1)" -- "$cur"; compgen -f -X '!*.qpk' -- "$cur") ;;
	info) mapfile -t COMPREPLY < <(compgen -W "$({ quarry list; quarry list -r; } 2>/dev/null | cut -d' ' -f1)" -- "$cur") ;;
	remove | upgrade | files | verify) mapfile -t COMPREPLY < <(compgen -W "$(quarry list 2>/dev/null | cut -d' ' -f1)" -- "$cur") ;;
	mark)
		if [[ $prev == mark ]]; then
			mapfile -t COMPREPLY < <(compgen -W "explicit dependency" -- "$cur")
		else
			mapfile -t COMPREPLY < <(compgen -W "$(quarry list 2>/dev/null | cut -d' ' -f1)" -- "$cur")
		fi ;;
	owner) mapfile -t COMPREPLY < <(compgen -f -- "$cur") ;;
	esac
}
complete -F _quarry quarry
