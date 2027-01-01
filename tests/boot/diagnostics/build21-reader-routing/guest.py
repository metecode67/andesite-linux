"""Status only; run in a disposable live session after capture has stopped."""
import json
import subprocess as sp
import time
from pathlib import Path

LIMIT = 2 * 1024 * 1024
FIELDS = ("sources", "running", "links", "active", "active_alsa", "pcm_running")
QUIET = dict(stdin=sp.DEVNULL, stderr=sp.DEVNULL)


def counts(objects):
    """Direct output links only; never return node names, IDs or arbitrary properties."""
    def kind(o):
        return o.get("type", "").removeprefix("PipeWire:Interface:")

    if not isinstance(objects, list) or not any(kind(o) == "Core" for o in objects):
        raise ValueError("incomplete graph")
    devices = {o["id"] for o in objects if kind(o) == "Device" and
               o.get("info", {}).get("props", {}).get("device.api") == "alsa"}
    sources, sinks, alsa, running = set(), set(), set(), 0
    for o in objects:
        if kind(o) != "Node":
            continue
        i = o["info"]
        props = i.get("props", {})
        if props.get("media.class") == "Stream/Output/Audio" and props.get("media.role") == "Accessibility":
            sources.add(o["id"])
            running += i.get("state") == "running"
        elif props.get("media.class") == "Audio/Sink":
            sinks.add(o["id"])
            if (props.get("device.id") in devices or props.get("device.api") == "alsa" or
                    str(props.get("node.name", "")).startswith("alsa_output.")):
                alsa.add(o["id"])
    links = [o["info"] for o in objects if kind(o) == "Link" and
             o["info"].get("output-node-id") in sources and o["info"].get("input-node-id") in sinks]
    active = [link for link in links if link.get("state") == "active"]
    return (len(sources), running, len(links), len(active), sum(link["input-node-id"] in alsa for link in active))


def pcm_running(root=Path("/proc/asound")):
    # The first line is 'closed' or 'state: ...'. Do not read/log owners or device names.
    n = 0
    for path in sorted(root.glob("card[0-9]*/pcm[0-9]*p/sub[0-9]*/status"))[:32]:
        try:
            with path.open("rb", buffering=0) as f:
                n += f.readline(64).split() == [b"state:", b"RUNNING"]
        except OSError:
            pass
    return n


def snapshot():
    # Never retain or print the graph. Bound the time and bytes before decoding.
    with sp.Popen(["timeout", "-k", "1", "2", "pw-dump"], stdout=sp.PIPE, **QUIET) as p:
        raw = p.stdout.read(LIMIT + 1)
        p.stdout.close()
        if p.wait() or len(raw) > LIMIT:
            raise ValueError("graph unavailable")
    return (*counts(json.loads(raw)), pcm_running())


def owner(name):
    try:
        r = sp.run(["gdbus", "call", "-e", "-d", "org.freedesktop.DBus", "-o", "/org/freedesktop/DBus",
                    "-m", "org.freedesktop.DBus.NameHasOwner", name], stdout=sp.PIPE, timeout=3, **QUIET)
        return {b"(true,)": "yes", b"(false,)": "no"}.get(r.stdout.strip(), "unknown") if not r.returncode else "unknown"
    except (OSError, sp.TimeoutExpired):
        return "unknown"


def baseline():
    # TTS from earlier focus changes can still be queued. Distinguish a quiet
    # accessibility graph from a busy or unreadable one; no sample data is used.
    stop = time.monotonic() + 8
    quiet_since = None
    result = "unknown"
    for _ in range(16):
        try:
            _, running, _, active, _, _ = snapshot()
            now = time.monotonic()
            result = "busy" if running or active else "unknown"
            if running or active:
                quiet_since = None
            elif quiet_since is None:
                quiet_since = now
            elif now - quiet_since >= 1:
                return "quiet"
        except (OSError, ValueError, TypeError, AttributeError, KeyError):
            quiet_since, result = None, "unknown"
        if time.monotonic() >= stop:
            break
        time.sleep(.30)
    return result


def observe(phase, seconds=12):
    maxima, ok, errors = [0] * len(FIELDS), 0, 0
    stop = time.monotonic() + seconds
    for _ in range(20):
        try:
            maxima = list(map(max, maxima, snapshot()))
            ok += 1
        except (OSError, ValueError, TypeError, AttributeError, KeyError):
            errors += 1
        if time.monotonic() >= stop:
            break
        time.sleep(.30)
    fields = " ".join(f"{k}={v}" for k, v in zip(FIELDS, maxima, strict=True))
    print(f"reader-v2 {phase} samples={ok} errors={errors} {fields}", flush=True)


def main():
    manager = owner("org.freedesktop.a11y.Manager")
    client = owner("org.gnome.Orca.KeyboardMonitor")
    print(f"reader-v2 ready manager={manager} client={client} baseline={baseline()}", flush=True)
    observe("orca")  # the host issues the fixed timestamp cue after seeing 'ready'
    print(f"reader-v2 direct-base={baseline()}", flush=True)
    request = None
    result = "unavailable"
    try:
        request = sp.Popen(["spd-say", "-w", "-o", "espeak-ng", "-r", "-50", "Audio check. One, two, three, four, five."],
                           stdout=sp.DEVNULL, **QUIET)
        observe("direct")
        rc = request.poll()
        result = "pending" if rc is None else ("ok" if rc == 0 else "failed")
    except OSError:
        zeros = " ".join(f"{k}=0" for k in FIELDS)
        print(f"reader-v2 direct samples=0 errors=1 {zeros}", flush=True)
    finally:
        if request is not None and request.poll() is None:
            request.kill()  # only our own bounded control client, never another speaker
            request.wait()
    print(f"reader-v2 end request={result}", flush=True)


if __name__ == "__main__":
    main()
