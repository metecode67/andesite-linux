# Name the package that has an unknown command. Interactive shells only.
command_not_found_handle() {
	local pkgs
	printf '%s: command not found\n' "$1" >&2
	if [[ $1 != */* ]] && mapfile -t pkgs < <(quarry --porcelain provides -- "$1" 2>/dev/null) && ((${#pkgs[@]})); then
		if ((${#pkgs[@]} == 1)); then
			printf 'Install it with: doas quarry install %s\n' "${pkgs[0]}" >&2
		else
			printf 'It is in these packages: %s\n' "${pkgs[*]}" >&2
		fi
	fi
	return 127
}
