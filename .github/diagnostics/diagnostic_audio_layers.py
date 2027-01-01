#!/usr/bin/env python3
"""Compare the exact trial ISOs on one runner; diagnostic only, no test PASS."""
import argparse
import hashlib
import http.server
import json
import re
import runpy
import secrets
import tempfile
import threading
import time
import wave
from pathlib import Path


def wav_stats(path, audio_peak, pre_action=None):
    """Only numeric metrics are retained; capture data stays in temp storage."""
    size = path.stat().st_size
    with wave.open(str(path), "rb") as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (2, 2, 44100):
            raise ValueError("unexpected capture format")
        frames = w.getnframes()
    if size < 44 or size - 44 != frames * 4:
        raise ValueError("capture length inconsistent with PCM frame count")
    with path.open("rb") as stream:
        stream.seek(44)
        peak = audio_peak(stream)
        after = None
        if isinstance(pre_action, int) and 0 <= pre_action <= size - 44 and pre_action % 4 == 0:
            stream.seek(44 + pre_action)
            after = audio_peak(stream)
    return {"file_bytes": size, "pcm_bytes": size - 44, "frames": frames, "pcm_peak": peak,
            # HMP counts attempted writes, not by itself proof of file
            # alignment; keep the offset peak separate from whole capture.
            "pcm_peak_after_pre_action_hmp_offset": after}


def hmp(vm, cmd):
    return vm.command("human-monitor-command", **{"command-line": cmd})


def capture_count(vm):
    """QEMU 8.2 wavcapture prints attempted fwrite bytes; not a PCM proof."""
    try:
        out = hmp(vm, "info capture")
        m = re.findall(r"Capturing audio\(44100,16,2\) to .+: (\d+) bytes", out)
        return int(m[0]) if len(m) == 1 else None
    except Exception:
        return None


def plain(s):
    return re.sub(r"\x1b(\[[0-9;?]*[A-Za-z]|\][^\a]*\a|[()][A-Z0-9])|\r", "", s)


def wait_phase(vm, tag, phase, slow, seconds, on_poll=None):
    marker = f"diag-{tag} "
    begin = re.compile(r"^" + re.escape(marker + "begin " + phase) + r"$", re.M)
    end = re.compile(r"^" + re.escape(marker + "end " + phase) + r" rc=(\d+) busy=([01])$", re.M)
    deadline = time.monotonic() + seconds * slow
    while time.monotonic() < deadline:
        buf = plain(vm.buf)
        start = begin.search(buf)
        stop = end.search(buf, start.end()) if start else None
        if stop:
            # The script sends only typed allowlisted node names, audio graph
            # states/pointers, tool availability and numeric statuses with this tag.
            lines = [line[len(marker):] for line in buf[start.end():stop.start()].splitlines()
                     if line.startswith(marker)]
            vm.buf = buf[stop.end():]
            return {"rc": int(stop[1]), "busy": bool(int(stop[2])), "guest": lines[:200]}
        if vm.proc.poll() is not None or vm._read(1) is None:
            raise RuntimeError(f"{phase}: guest ended")
        if on_poll:
            on_poll()
    raise TimeoutError(f"{phase}: guest phase deadline")


def captured_phase(vm, phase, tag, slow, audio_peak, scratch):
    wav = scratch / f"{phase}.wav"
    result = {"phase": phase}
    counts = []
    visible = []

    def sample():
        n = capture_count(vm)
        if n is not None:
            counts.append(n)
        try:
            visible.append(wav.stat().st_size)
        except OSError:
            pass

    # Type the command before recording: minimize nonphase activity and
    # never record the whole guest or any authentication input.
    vm.type(f"sh /tmp/diag-audio-probe {phase} {tag} | doas tee /dev/ttyS0 >/dev/null")
    reply = hmp(vm, f"wavcapture {json.dumps(str(wav))} reader 44100 16 2")
    if reply.strip():
        raise RuntimeError("wavcapture rejected")
    try:
        sample()
        result["pre_action_hmp_bytes"] = counts[-1] if counts else None
        result["pre_action_visible_file_bytes"] = visible[-1] if visible else None
        vm.key("ret")
        result.update(wait_phase(vm, tag, phase, slow, 50, sample))
        sample()
    except (RuntimeError, TimeoutError) as e:
        result["error"] = str(e)
    except Exception as e:
        result["error"] = type(e).__name__
    finally:
        # Keep attempted bytes separate from actual post-close file metrics.
        result["hmp_max_attempted_bytes"] = max(counts) if counts else None
        result["visible_max_file_bytes"] = max(visible) if visible else None
        try:
            stopped = hmp(vm, "stopcapture 0")
            if stopped.strip():
                raise RuntimeError("stopcapture rejected")
            result.update(wav_stats(wav, audio_peak, result.get("pre_action_hmp_bytes")))
        except Exception as e:
            result["wav_metrics_unavailable"] = True
            result["error"] = result.get("error", type(e).__name__)
        finally:
            wav.unlink(missing_ok=True)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", required=True, type=Path)
    ap.add_argument("--iso", required=True, type=Path)
    ap.add_argument("--output", required=True, type=Path)
    args = ap.parse_args()
    helpers = runpy.run_path(str(args.repo.resolve() / "tests/boot/run"))
    slow, ctx = helpers["SLOW"], helpers["Context"](str(args.iso.resolve()))
    if not ctx.desktop:
        ap.error("requires actual Desktop ISO")
    # No remote code or arbitrary guest URL. A single, fixed, sha256-checked
    # script is offered on a random local path to QEMU user-mode networking.
    guest = Path(__file__).with_name("guest_audio_layers.sh").read_bytes()
    sha = hashlib.sha256(guest).hexdigest()
    tag = secrets.token_hex(5)
    resource = "/" + tag

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != resource:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(guest)))
            self.end_headers()
            self.wfile.write(guest)

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    result = {"diagnostic_only": True, "case": "diagnostic_audio_layers", "slow": slow,
              "guest_script_sha256": sha, "layers": []}
    try:
        with tempfile.TemporaryDirectory(prefix="andesite-audio-layers-") as tmp:
            scratch = Path(tmp)
            # All VM output, screenshots and audio are temporary and never
            # uploaded. Only the structured result below leaves this script.
            with ctx.vm(scratch, "audio-layers", iso=ctx.iso, memory=3072,
                        log=lambda _: None, extra=helpers["READER_CARD"]) as vm:
                vm.qmp.settimeout(5 * slow)
                vm.wait_picture("grub", 60)
                vm.key("ret")
                helpers["wait_desktop"](vm, "welcome", 90)
                vm.key("meta_l", "ret")
                time.sleep(4 * slow)
                url = f"http://10.0.2.2:{server.server_port}{resource}"
                vm.type(f"curl -fsS --max-time 12 {url} -o /tmp/diag-audio-probe && "
                        f"echo {sha} ' /tmp/diag-audio-probe' | sha256sum -c >/dev/null && "
                        f"sh /tmp/diag-audio-probe init {tag} | doas tee /dev/ttyS0 >/dev/null\n")
                result["init"] = wait_phase(vm, tag, "init", slow, 30)
                if result["init"]["rc"] != 0:
                    raise RuntimeError("guest fixture initialization failed")
                for phase in ("speech", "default", "pipewire", "direct"):
                    report = captured_phase(vm, phase, tag, slow, helpers["audio_peak"], scratch)
                    result["layers"].append(report)
                    if "error" in report:
                        raise RuntimeError("phase could not complete; capture observations retained")
                    # Off-profile retry only when the actual hardware attempt
                    # reported EBUSY, and only on this disposable live VM.
                    if phase == "direct" and report.get("busy"):
                        report = captured_phase(vm, "direct-off", tag, slow, helpers["audio_peak"], scratch)
                        result["layers"].append(report)
                        if "error" in report:
                            raise RuntimeError("direct-off phase could not complete")
                # Capture is finished. No boot or application test is declared.
                result["completed"] = True
    except Exception as e:
        result["completed"] = False
        # Do not copy raw exceptions with paths/monitor replies/guest output.
        result["diagnostic_error"] = type(e).__name__
    finally:
        server.shutdown()
        server.server_close()
        args.output.write_text(json.dumps(result, indent=2) + "\n")
        print(json.dumps(result, indent=2), flush=True)
    return 0 if result.get("completed") else 1


if __name__ == "__main__":
    raise SystemExit(main())
