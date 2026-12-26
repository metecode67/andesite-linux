# /etc/bash.bashrc: interactive bash, for all users.
[[ $- == *i* ]] || return
shopt -s checkwinsize histappend globstar
HISTCONTROL=ignoreboth HISTSIZE=10000 HISTFILESIZE=20000
if [[ $TERM != dumb ]]; then
	if ((EUID == 0)); then
		PS1='\[\e[1;31m\]\h\[\e[0m\]:\[\e[1;34m\]\w\[\e[0m\]# '
	else
		PS1='\[\e[1;32m\]\u@\h\[\e[0m\]:\[\e[1;34m\]\w\[\e[0m\]$ '
	fi
	case $TERM in xterm*|foot*|tmux*) PS1="\[\e]0;\u@\h: \w\a\]$PS1" ;; esac
	alias ls='ls --color=auto' grep='grep --color=auto'
fi
alias ll='ls -lh' la='ls -A'
[[ -r /usr/share/bash-completion/bash_completion ]] && . /usr/share/bash-completion/bash_completion
:
