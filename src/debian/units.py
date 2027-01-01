"""Turn the text of a systemd service unit into a dinit service, or refuse it.

This is only a function from text to text: nothing is installed, started or written.
A service is refused when it would run as root (no User=, or User=root), when its user
cannot be represented safely, and when it uses any setting that is not understood here
(including the hardening settings, which dinit cannot enforce in the same way).
"""
import math
import re
import shlex

MAX_UNIT = 256 * 1024

_SECTION = re.compile(r"^\[([A-Za-z0-9-]+)\]$")
_KEY = re.compile(r"^[A-Za-z][A-Za-z0-9-]*$")
_USER = re.compile(r"^[A-Za-z_][A-Za-z0-9_.-]*$")
_ENV_KEY = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_TIME = re.compile(r"([0-9]+(?:\.[0-9]+)?)\s*(usec|us|msec|ms|seconds|second|sec|s|minutes|minute|min|m|hours|hour|hr|h|days|day|d|weeks|week|w)?")
_UNITS = {"us": 1e-6, "usec": 1e-6, "ms": 1e-3, "msec": 1e-3, "s": 1, "sec": 1, "second": 1, "seconds": 1,
          "m": 60, "min": 60, "minute": 60, "minutes": 60, "h": 3600, "hr": 3600, "hour": 3600, "hours": 3600,
          "d": 86400, "day": 86400, "days": 86400, "w": 604800, "week": 604800, "weeks": 604800}

_LIST_KEYS = {
    "ExecStart", "ExecStartPre", "ExecStartPost", "ExecStop", "ExecStopPost", "ExecReload",
    "Environment", "EnvironmentFile",
    "After", "Before", "Wants", "Requires", "Requisite", "BindsTo", "PartOf", "Conflicts", "OnFailure",
    "WantedBy", "RequiredBy", "Alias", "Also",
}
_UNIT_DEPS = {"After", "Before", "Wants", "Requires", "Requisite", "BindsTo", "PartOf", "Conflicts", "OnFailure"}
_IGNORED_TARGETS = {
    "multi-user.target", "default.target", "basic.target", "sysinit.target", "local-fs.target",
    "local-fs-pre.target", "syslog.target", "sockets.target", "timers.target", "paths.target",
    "remote-fs.target", "nss-lookup.target", "swap.target",
}
_NETWORK_TARGETS = {"network.target", "network-online.target"}
_SERVICE_KEYS = {
    "Type", "ExecStart", "ExecStop", "User", "Group", "WorkingDirectory", "PIDFile",
    "Restart", "RestartSec", "TimeoutStartSec", "TimeoutStopSec", "RemainAfterExit",
    "Environment", "EnvironmentFile", "StandardOutput", "StandardError", "SyslogIdentifier",
}
_INSTALL_KEYS = {"WantedBy", "RequiredBy", "Alias", "Also", "DefaultInstance"}


def _check_text(text):
    """Return the unit as text, or raise ValueError for damaged or oversized input."""
    if isinstance(text, (bytes, bytearray)):
        if len(text) > MAX_UNIT:
            raise ValueError("unit is too large")
        try:
            text = bytes(text).decode("utf-8")
        except UnicodeDecodeError:
            raise ValueError("unit is not valid UTF-8 text") from None
    elif not isinstance(text, str):
        raise ValueError("unit text must be str")
    if len(text) > MAX_UNIT:
        raise ValueError("unit is too large")
    try:
        raw = text.encode("utf-8")
    except UnicodeEncodeError:
        raise ValueError("unit is not valid UTF-8 text") from None
    if len(raw) > MAX_UNIT:
        raise ValueError("unit is too large")
    if re.search(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]", text):
        raise ValueError("unit contains control characters")
    return text.replace("\r\n", "\n").replace("\r", "\n")


def _entries(text):
    entries, section, buf, start = [], None, None, 0
    lines = _check_text(text).split("\n")
    if lines and not lines[-1]:
        lines.pop()
    for number, raw in enumerate(lines, 1):
        line = raw.rstrip()
        if buf is None:
            if not line.strip() or line.lstrip().startswith(("#", ";")):
                continue
            if line.endswith("\\"):
                buf, start = line[:-1].rstrip() + " ", number
                continue
            content, origin = line, number
        else:
            line = line.lstrip()
            if line.endswith("\\"):
                buf += line[:-1].rstrip() + " "
                continue
            content, origin = (buf + line).strip(), start
            buf = None
        header = _SECTION.fullmatch(content.strip())
        if header:
            section = header[1]
            if section not in ("Unit", "Service", "Install"):
                raise ValueError(f"line {origin}: [{section}] is not a service unit section")
            continue
        if section is None:
            raise ValueError(f"line {origin}: setting outside a section")
        if "=" not in content:
            raise ValueError(f"line {origin}: expected Setting=Value")
        key, _, value = content.partition("=")
        key = key.strip()
        if not _KEY.fullmatch(key):
            raise ValueError(f"line {origin}: bad setting name {key!r}")
        entries.append((section, key, value.strip(), origin))
    if buf is not None:
        raise ValueError(f"line {start}: unfinished continuation")
    return entries


def _collect(entries):
    values, where = {}, {}
    for section, key, value, line in entries:
        k = (section, key)
        arr = values.setdefault(k, [])
        where.setdefault(k, line)
        if not value:
            arr.clear()
        elif key in _LIST_KEYS:
            arr.append(value)
        else:
            arr[:] = [value]
    return values, where


def _scalar(values, key, section="Service"):
    arr = values.get((section, key), [])
    return arr[-1] if arr else None


def _list(values, section, key):
    return values.get((section, key), [])


def _seconds(value, setting):
    text = value.strip()
    if not text:
        raise ValueError(f"{setting}= is empty")
    if text.lower() == "infinity":
        return math.inf
    pos, total = 0, 0.0
    for m in _TIME.finditer(text):
        if m.start() != pos and text[pos:m.start()].strip():
            raise ValueError(f"{setting}={value!r}: cannot read the time")
        unit = (m[2] or "s").lower()
        if unit not in _UNITS:
            raise ValueError(f"{setting}={value!r}: unknown time unit {m[2]}")
        total += float(m[1]) * _UNITS[unit]
        pos = m.end()
    if pos == 0 or text[pos:].strip():
        raise ValueError(f"{setting}={value!r}: cannot read the time")
    return total


def _format_seconds(number):
    if number == int(number):
        return str(int(number))
    return f"{number:.6f}".rstrip("0").rstrip(".")


def _word(token):
    """One dinit command token, quoted and with its special characters escaped."""
    if token and all(not c.isspace() and c not in '"\\#$' for c in token):
        return token
    escaped = token.replace("\\", "\\\\").replace('"', '\\"').replace("$", "$$")
    return f'"{escaped}"'


def _value(text):
    """A dinit property value, quoted when whitespace or comment characters need it."""
    if text and text == text.strip() and "  " not in text and not any(c in text for c in '"\\#'):
        return text
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def _command(value, setting):
    text = value.lstrip()
    if not text:
        raise ValueError(f"{setting}= is empty")
    if text[0] in "-@:+!":
        raise ValueError(f"{setting} prefix {text[0]!r} is not supported")
    if "%" in text:
        raise ValueError(f"{setting} uses a systemd % specifier, which is not supported")
    if "$" in text:
        raise ValueError(f"{setting} uses environment variable substitution, which is not supported")
    try:
        tokens = shlex.split(text, posix=True)
    except ValueError as e:
        raise ValueError(f"{setting}: cannot read command: {e}") from None
    if not tokens:
        raise ValueError(f"{setting}= is empty")
    if not tokens[0].startswith("/") or tokens[0] == "/" or ".." in tokens[0].split("/"):
        raise ValueError(f"{setting}: executable must be an absolute path: {tokens[0]!r}")
    return tokens


def _environment(values):
    env = []
    for raw in _list(values, "Service", "Environment"):
        try:
            words = shlex.split(raw, posix=True)
        except ValueError as e:
            raise ValueError(f"Environment=: cannot read value: {e}") from None
        for word in words:
            name, sep, value = word.partition("=")
            if not sep or not _ENV_KEY.fullmatch(name):
                raise ValueError(f"Environment= expects NAME=VALUE, not {word!r}")
            env.append(f"{name}={value}")
    return env


def _render(tokens, env):
    all_tokens = (["/usr/bin/env"] + env if env else []) + tokens
    return " ".join(_word(t) for t in all_tokens)


def convert(text):
    """Convert the text of a systemd .service unit to a dinit service.

    Returns the dinit service text. Raises ValueError with the reason when the unit
    is damaged, runs as root, has no User=, or uses a setting that is not supported.
    """
    values, where = _collect(_entries(text))

    # First and always: never produce a service that runs as root.
    user = _scalar(values, "User")
    if user is None or not user:
        raise ValueError("refuses to run as root: the unit has no User=")
    if user.lower() == "root" or user == "0":
        raise ValueError(f"refuses to run as root: User={user}")
    if user.isdigit():
        raise ValueError(f"User={user} is a numeric id; dinit would keep its own group, use a user name")
    if not _USER.fullmatch(user):
        raise ValueError(f"not a usable user name: {user!r}")

    for (section, key), line in where.items():
        if section == "Unit":
            if key not in {"Description", "Documentation"} | _UNIT_DEPS:
                raise ValueError(f"line {line}: unknown or unsupported [Unit] setting {key}=")
        elif section == "Install":
            if key not in _INSTALL_KEYS:
                raise ValueError(f"line {line}: unknown or unsupported [Install] setting {key}=")
        elif section == "Service":
            if key not in _SERVICE_KEYS:
                raise ValueError(f"line {line}: unknown or unsupported [Service] setting {key}=")

    if _scalar(values, "Group") is not None:
        raise ValueError("Group= is not supported: dinit run-as uses the user's primary group")
    if _scalar(values, "RemainAfterExit") is not None and _scalar(values, "RemainAfterExit").lower() not in ("no", "false"):
        raise ValueError("RemainAfterExit= is not supported")

    starts = _list(values, "Service", "ExecStart")
    if not starts:
        raise ValueError("no ExecStart= in the service")
    if len(starts) > 1:
        raise ValueError("only one ExecStart= is supported")
    command = _command(starts[0], "ExecStart")

    stops = _list(values, "Service", "ExecStop")
    if len(stops) > 1:
        raise ValueError("only one ExecStop= is supported")
    stop = _command(stops[0], "ExecStop") if stops else None

    kind = (_scalar(values, "Type") or "simple").lower()
    if kind in ("simple", "exec"):
        service_type = "process"
    elif kind == "forking":
        service_type = "bgprocess"
    elif kind == "oneshot":
        service_type = "scripted"
    elif kind in ("notify", "notify-reload"):
        raise ValueError(f"Type={kind} is not supported: dinit has no systemd readiness notification")
    else:
        raise ValueError(f"unsupported Type={kind}")

    pid_file = _scalar(values, "PIDFile")
    if service_type == "bgprocess":
        if not pid_file:
            raise ValueError("Type=forking needs PIDFile= for dinit")
        if not pid_file.startswith("/") or "%" in pid_file or "$" in pid_file:
            raise ValueError(f"PIDFile= must be an absolute path without specifiers: {pid_file!r}")
    elif pid_file is not None:
        raise ValueError("PIDFile= is only supported with Type=forking")

    working = _scalar(values, "WorkingDirectory")
    if working is not None:
        if working.startswith("-") or not working.startswith("/") or "%" in working or "$" in working:
            raise ValueError(f"WorkingDirectory= must be an absolute path without specifiers: {working!r}")

    env_files = _list(values, "Service", "EnvironmentFile")
    if len(env_files) > 1:
        raise ValueError("only one EnvironmentFile= is supported")
    env_file = None
    if env_files:
        try:
            paths = shlex.split(env_files[0], posix=True)
        except ValueError as e:
            raise ValueError(f"EnvironmentFile=: cannot read value: {e}") from None
        if len(paths) != 1 or paths[0].startswith("-") or not paths[0].startswith("/") or "%" in paths[0] or "$" in paths[0]:
            raise ValueError(f"EnvironmentFile= must be one absolute path without specifiers: {env_files[0]!r}")
        env_file = paths[0]

    restart = (_scalar(values, "Restart") or "no").lower()
    restart_map = {"no": "false", "false": "false", "on-failure": "on-failure", "always": "true"}
    if restart not in restart_map:
        raise ValueError(f"Restart={restart} cannot be represented in dinit")
    if service_type == "scripted" and restart_map[restart] != "false":
        raise ValueError("Restart= with Type=oneshot is not supported")

    restart_delay = None
    if _scalar(values, "RestartSec") is not None:
        delay = _seconds(_scalar(values, "RestartSec"), "RestartSec")
        if math.isinf(delay):
            raise ValueError("RestartSec=infinity is not supported")
        restart_delay = _format_seconds(delay)

    times = {}
    for key, prop in (("TimeoutStartSec", "start-timeout"), ("TimeoutStopSec", "stop-timeout")):
        if _scalar(values, key) is not None:
            seconds = _seconds(_scalar(values, key), key)
            times[prop] = "0" if math.isinf(seconds) else _format_seconds(seconds)

    log_type = "buffer"
    for key in ("StandardOutput", "StandardError"):
        value = _scalar(values, key)
        if value is not None and value not in ("journal", "syslog", "inherit", "journal-or-kmsg", "kmsg", "null"):
            raise ValueError(f"{key}={value} is not supported")
    if _scalar(values, "StandardOutput") == "null" and _scalar(values, "StandardError") == "null":
        log_type = "none"

    env = _environment(values)
    if env_file and env:
        # systemd lets later EnvironmentFile assignments override Environment
        # defaults. Our env command runs after dinit has loaded env-file, so
        # the order would be reversed. A pure text converter cannot inspect
        # the file (which may be generated or changed at service start).
        raise ValueError("EnvironmentFile= can override Environment= in systemd; cannot represent both")

    depends, after, before = ["sysinit"], [], []
    for key in _UNIT_DEPS:
        for raw in _list(values, "Unit", key):
            for target in raw.split():
                if target in _IGNORED_TARGETS:
                    continue
                if target in _NETWORK_TARGETS:
                    if key == "After":
                        after.append("network")
                    elif key == "Before":
                        before.append("network")
                    elif key == "Wants":
                        after.append("network")
                    elif key in ("Requires", "Requisite", "BindsTo"):
                        depends.append("network")
                    else:
                        raise ValueError(f"[Unit] {key}={target} is not supported")
                else:
                    raise ValueError(f"[Unit] {key}={target} names a unit that dinit does not have")

    def unique(items):
        return list(dict.fromkeys(items))

    lines = []
    description = _scalar(values, "Description", "Unit")
    if description:
        lines.append(f"description = {_value(description)}")
    lines.append(f"type = {service_type}")
    lines.append(f"command = {_render(command, env)}")
    if stop:
        lines.append(f"stop-command = {_render(stop, env)}")
    if working is not None:
        lines.append(f"working-dir = {_word(working)}")
    if pid_file:
        lines.append(f"pid-file = {_word(pid_file)}")
    lines.append(f"run-as = {user}")
    if env_file:
        lines.append(f"env-file = {_word(env_file)}")
    for item in unique(depends):
        lines.append(f"depends-on: {item}")
    for item in unique(after):
        lines.append(f"after: {item}")
    for item in unique(before):
        lines.append(f"before: {item}")
    lines.append(f"log-type = {log_type}")
    lines.append(f"restart = {restart_map[restart]}")
    if restart_delay is not None:
        lines.append(f"restart-delay = {restart_delay}")
    for prop in ("start-timeout", "stop-timeout"):
        if prop in times:
            lines.append(f"{prop} = {times[prop]}")
    if service_type in ("process", "bgprocess"):
        lines.append("smooth-recovery = no")
    return "\n".join(lines) + "\n"


to_dinit = convert
