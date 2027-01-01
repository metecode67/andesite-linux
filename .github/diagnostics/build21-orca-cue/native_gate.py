# Exact functions from build #21 at 45e9b972; no native environment is executed.
import array
import sys
import os
import json
import time
def audio_peak(stream):
    """Peak of newly written QEMU signed 16-bit little-endian samples, in bounded reads."""
    peak = 0
    start = stream.tell()
    end = stream.seek(0, os.SEEK_END)
    stream.seek(start)
    left = (end - start) & ~1  # leave any half-written sample for the next poll
    while left > 0:
        data = stream.read(min(left, 64 * 1024))
        if not data:
            break
        samples = array.array("h", data)
        if sys.byteorder == "big":
            samples.byteswap()
        peak = max(peak, max(map(abs, samples)))
        left -= len(data)
    return peak


def check_reader_output(vm, wav, start, prompt, *, discard=False):
    """Look for sound only during the reader action, not a boot chime or login."""
    def monitor(command):
        reply = vm.command("human-monitor-command", **{"command-line": command})
        check(not reply.strip(), f"{vm.name}: audio monitor: {reply.strip()}")

    # wavcapture truncates the file and attaches to the selected audio backend.
    # The 8.2 QEMU in the build uses a 44-byte PCM header, finalized on stop.
    monitor(f"wavcapture {json.dumps(str(wav), ensure_ascii=False)} reader 44100 16 2")
    probe_failed = False
    try:
        with wav.open("rb") as stream:
            if discard:
                wav.unlink()  # Only our and QEMU's open descriptors can access it.
            stream.seek(44)
            quiet = time.monotonic()
            baseline_end = quiet + 60 * SLOW
            # Ignore queued output already in the audio pipeline. A peak in
            # this baseline can never satisfy the cue below.
            while True:
                time.sleep(0.5)
                now = time.monotonic()
                if audio_peak(stream) > 1000:
                    quiet = now
                check(now < baseline_end, f"{vm.name}: audio did not settle before the reader action")
                if now - quiet >= 2 * SLOW:
                    break
            start()
            # A slow-to-settle baseline must not consume the response window.
            response_end = time.monotonic() + 60 * SLOW
            while True:
                peak = audio_peak(stream)
                if peak > 1000:
                    say(f"{vm.name}: sound after reader action (PCM peak {peak})")
                    return
                check(time.monotonic() < response_end, f"{vm.name}: no sound after the reader action")
                time.sleep(2)
                prompt()
    except BaseException:
        probe_failed = True
        raise
    finally:
        try:
            monitor("stopcapture 0")  # the only capture in this test VM
        except Exception as e:
            if not probe_failed:
                raise
            # Preserve the failure that actually caused the probe to stop.
            say(f"{vm.name}: stopping reader capture also failed: {e}")


