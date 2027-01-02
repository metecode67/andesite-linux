"""From the text of a systemd unit to the text of a dinit service, or a refusal that says why.

It is a function from text to text: nothing is installed, started or written, and nobody is asked whether
a user or a file exists. Whoever turns a service on has to look that its user is not root under another name.

dinit has no part of the protections of systemd (ProtectSystem, SystemCallFilter and so on), so a unit
that has one is refused, and so is every setting that is not known here or would mean something else. Where
systemd and dinit have different defaults, the service says what systemd does.
"""
import re
import shlex

MAX = 256 * 1024
TIME = {"": 1, "s": 1, "sec": 1, "second": 1, "seconds": 1, "ms": 1e-3, "msec": 1e-3, "m": 60, "min": 60, "minute": 60, "minutes": 60,
        "h": 3600, "hr": 3600, "hour": 3600, "hours": 3600}  # M is a month
YES, NO = {"1", "yes", "y", "true", "t", "on"}, {"0", "no", "n", "false", "f", "off"}

EARLY = {"basic.target", "sysinit.target", "local-fs.target", "remote-fs.target", "swap.target", "tmp.mount",
         "nss-lookup.target", "nss-user-lookup.target", "syslog.target"}  # which sysinit has done
NETWORK = {"network.target", "network-online.target"}
BOOT = {"multi-user.target", "default.target", "graphical.target"}

MANY = {"After", "Wants", "Requires", "Documentation", "WantedBy", "Alias", "Environment"}  # the others can be there once
KNOWN = {"Unit": {"Description", "Documentation", "After", "Wants", "Requires"},
         "Service": {"Type", "NotifyAccess", "ExecStart", "ExecStop", "User", "WorkingDirectory", "Environment", "Restart", "RestartSec",
                     "TimeoutStartSec", "TimeoutStopSec", "RemainAfterExit", "StandardOutput", "StandardError", "SyslogIdentifier"},
         "Install": {"WantedBy", "Alias"}}


def settings(text):
    """{section: {setting: [value]}}, read as systemd does (conf-parser.c), or a refusal where that is not certain."""
    if len(text) > MAX:
        raise ValueError("The unit is too long")
    if re.search(r"[\x00-\x08\x0b-\x1f\x7f-\x9f\ufeff\u2028\u2029]", text):
        raise ValueError("The unit has control characters")
    r, section, line = {}, None, ""
    for part in text.split("\n"):
        part = part.lstrip(" \t")
        if part[:1] in ("#", ";"):  # also in the middle of a setting of several lines
            continue
        more = part.endswith("\\")
        line += part[:-1] + " " if more else part
        if "\\" in line:  # an escape, or one at the end of the line, which then does not go on
            raise ValueError("The unit has a backslash, which can mean several things")
        if more:
            continue
        line, whole = "", line.strip(" \t")
        if not whole:
            continue
        if whole[0] == "[":
            section = whole[1:-1]
            if whole[-1] != "]" or section not in KNOWN:
                raise ValueError(f"{whole} is not a part of a service")
            continue
        key, equals, value = (s.strip(" \t") for s in whole.partition("="))
        if not section or not equals:
            raise ValueError(f"Not a setting: {whole[:60]}")
        if key not in KNOWN[section]:
            raise ValueError(f"{key} is not supported")
        if not value:  # which takes back what was there, for some settings
            raise ValueError(f"{key} has no value")
        values = r.setdefault(section, {}).setdefault(key, [])
        if values and key not in MANY:
            raise ValueError(f"{key} is there twice")
        values.append(value)
    if line:
        raise ValueError("The last setting does not end")
    return r


def words(value, key):
    if "%" in value or "$" in value:
        raise ValueError(f"{key} has a variable")
    lexer = shlex.shlex(value, posix=True, punctuation_chars=False)
    lexer.whitespace, lexer.whitespace_split, lexer.commenters, lexer.escape = " \t", True, "", ""
    try:
        r = list(lexer)
    except ValueError:
        raise ValueError(f"{key} has a quote that does not end") from None
    if ";" in r:
        raise ValueError(f"{key} has several commands")
    return r


def quoted(word):
    """A word for dinit. Backslashes and variables did not get this far."""
    if '"' in word:
        raise ValueError("A quote inside a word is not supported")
    return word if re.fullmatch(r"[\w./:=,@+-]+", word, re.A) else f'"{word}"'


def command(value, key, env):
    if value[0] != "/":  # also the prefixes, such as + for root
        raise ValueError(f"{key} does not start with a path")
    r = words(value, key)
    if "=" in r[0]:  # env would take it for a variable
        raise ValueError(f"{key} has a path with =")
    return " ".join(quoted(w) for w in (["/usr/bin/env", *env] if env else []) + r)


def seconds(value, key):
    """For dinit, where 0 stands for no limit, as it does in systemd's settings for the start and the stop."""
    if value == "infinity" and key != "RestartSec":
        return "0"
    if not re.fullmatch(r"(\d{1,9}(\.\d{1,3})? *([a-z]+|$) *)+", value, re.A):
        raise ValueError(f"{key} is not a time: {value[:40]}")
    total = 0
    for number, unit in re.findall(r"([\d.]+) *([a-z]*)", value, re.A):
        if unit not in TIME:
            raise ValueError(f"{key} is not a time: {value[:40]}")
        total += float(number) * TIME[unit]
    if total > 1e7 or 0 < total < 1e-3:
        raise ValueError(f"{key} is out of range")
    return f"{total:.3f}".rstrip("0").rstrip(".")


def convert(text):
    unit = settings(text)
    service, install = unit.get("Service", {}), unit.get("Install", {})

    def one(key, default=None):
        return service.get(key, [default])[0]

    user = one("User", "root")
    if user in ("root", "0"):
        raise ValueError("It runs as root")
    if not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", user, re.A):  # with a number, dinit would keep root's group
        raise ValueError(f"Not the name of a user: {user[:40]}")
    for target in " ".join(install.get("WantedBy", [])).split():
        if target not in BOOT:
            raise ValueError(f"It belongs to {target}")

    kind = one("Type", "simple")
    stays = one("RemainAfterExit", "no").lower()
    if stays not in YES | NO:
        raise ValueError("RemainAfterExit is neither yes nor no")
    if kind == "oneshot":  # dinit's scripted services are on until they are stopped
        if stays in NO or "Restart" in service:
            raise ValueError("It is over when its program ends, or starts again then")
    elif kind not in ("simple", "exec", "notify") or stays in YES:  # forking: root would signal whatever number is in a file of the user
        raise ValueError(f"Type={kind} is not supported" + " with RemainAfterExit" * (stays in YES))
    elif "ExecStop" in service:  # systemd signals what is left after it, and dinit does not
        raise ValueError("ExecStop is not supported for a program that goes on")

    env = []
    for word in (w for v in service.get("Environment", []) for w in words(v, "Environment")):
        if not re.match(r"[A-Za-z_][A-Za-z0-9_]*=", word):
            raise ValueError(f"Not a variable: {word[:40]}")
        env.append(word)
    if "ExecStart" not in service:
        raise ValueError("It starts nothing")

    out, err = one("StandardOutput", "journal"), one("StandardError", "inherit")
    log = [{"journal": "buffer", "null": "none"}.get(x) for x in (out, out if err == "inherit" else err)]
    if None in log or log[0] != log[1]:
        raise ValueError("Its output goes to several places, or to one that is not supported")
    where = one("WorkingDirectory", "/")
    if not re.fullmatch(r"(/[\w.@+-]+)+/?|/", where, re.A) or ".." in where.split("/"):
        raise ValueError("WorkingDirectory is not a plain path")

    depends = []
    for key, how in (("Requires", "depends-on"), ("Wants", "waits-for"), ("After", "after")):
        for target in " ".join(unit.get("Unit", {}).get(key, [])).split():
            if target not in EARLY | NETWORK or key == "Requires" and target == "network-online.target":
                raise ValueError(f"It needs {target[:60]}")
            if target in NETWORK:
                depends.append(f"{how}: network")
    restart = {"no": "no", "always": "yes", "on-failure": "on-failure"}.get(one("Restart", "no"))
    if not restart:
        raise ValueError(f"Restart={one('Restart')} is not supported")

    r = ["# Made from a unit of systemd"]
    if "network-online.target" in " ".join(unit.get("Unit", {}).get("After", [])).split():
        r.append("# It was to wait for an address, which may come later here")
    about = re.sub(r"[^\w .,:()/'+-]", " ", unit.get("Unit", {}).get("Description", [""])[0])
    if about.strip():
        r.append(f'description = "{" ".join(about.split())[:200]}"')
    r += ["type = " + ("scripted" if kind == "oneshot" else "process"), "command = " + command(one("ExecStart"), "ExecStart", env)]
    if "ExecStop" in service:
        r.append("stop-command = " + command(one("ExecStop"), "ExecStop", env))
    r += [f"run-as = {user}", "load-options: export-passwd-vars", f"working-dir = {where}", "depends-on: sysinit", *dict.fromkeys(depends),
          f"log-type = {log[0]}", f"restart = {restart}"]
    if restart != "no":
        r += ["restart-delay = " + seconds(one("RestartSec", "100ms"), "RestartSec"), "restart-limit-interval = 10", "restart-limit-count = 5"]
    r += ["start-timeout = " + seconds(one("TimeoutStartSec", "infinity" if kind == "oneshot" else "90"), "TimeoutStartSec"),
          "stop-timeout = " + seconds(one("TimeoutStopSec", "90"), "TimeoutStopSec")]
    return "\n".join(r) + "\n"
