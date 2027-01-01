#!/usr/bin/env python3
"""Exact live Orca-cue replay. Retain only fixed-category numeric evidence."""
import argparse
import contextlib
import hashlib
import json
import os
from pathlib import Path
import runpy
import signal
import subprocess
import tempfile
import time
import host_observer

SOURCE = "45e9b972ffda8c655db21bcb6851741f8530a75e"
ISO = {
    "19":"62f9c69b8b001a4202a4dffa76a5dd7ff9c070e7f8134b80c17055df49dd8d2c",
    "21":"e90412e23023f7ee297071665870f9b60e166905ab0a632817e7bb4c70ee29a3",
}
class CaseDeadline(BaseException): pass

def outcome(e,report,failure):
    if isinstance(e,CaseDeadline): return "case-deadline"
    if report.get("native_case")=="diagnostic-preflight-unavailable": return "observer-preflight-unavailable"
    if isinstance(e,failure) and str(e)=="screen-reader: no sound after the reader action":
        return "no-sound-after-reader-action"
    if isinstance(e,failure) and str(e)=="screen-reader: audio did not settle before the reader action":
        return "audio-did-not-settle"
    return "other-native-failure"

def bound(x,lo,hi):
    return x if type(x) is int and lo<=x<=hi else None

def evidence(report,case,mode,reason,seconds):
    rows=report.get("samples",[])
    arcs=report.get("button_ring_deltas")
    rows=[x for x in rows[:16] if host_observer.validate(x)] if type(rows) is list else []
    stable=any(r[0]==r[2]==1 and r[1]==r[3] and all(x>=0 for x in r[4:7]) for r in rows)
    observer=("not-requested" if mode=="pristine" else "preflight-unavailable" if
              report.get("preflight_restored") is not True else "stable-cue-sample" if stable else "no-stable-cue-sample")
    return {
        "diagnostic_only":True,"not_release_acceptance":True,
        "image":case,"iso_sha256":ISO[case],"source":SOURCE,"mode":mode,
        "native_case":report.get("native_case","not-completed") if report.get("native_case") in
            ("passed","failed","diagnostic-preflight-unavailable") else "not-completed",
        "reason":reason,"seconds":max(0,min(int(seconds),4000)),
        "preflight_restored":report.get("preflight_restored") if type(report.get("preflight_restored")) is bool else None,
        "prompts":bound(report.get("prompts"),0,4096),
        "max_native_postcue_peak":bound(report.get("max_native_postcue_peak"),0,32768),
        "postcue_polls":bound(report.get("postcue_polls"),0,4096),
        "final_frames_beyond_visible_baseline":bound(report.get("final_frames_beyond_visible_baseline"),0,50_000_000),
        "button_ring_deltas":([bound(x,0,10000) for x in arcs] if
            type(arcs) is list and len(arcs)==2 else None),
        "observer_evidence":observer,"samples":rows,
    }

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo",type=Path,required=True)
    ap.add_argument("--iso",type=Path,required=True)
    ap.add_argument("--image",choices=tuple(ISO),required=True)
    ap.add_argument("--mode",choices=("pristine","observed"),required=True)
    ap.add_argument("--output",type=Path,required=True)
    a=ap.parse_args()
    started=time.monotonic(); report={}; reason="input-unavailable"; failure=()
    # Never send the native harness's arbitrary exceptions, serial, screenshots,
    # session paths or guest output to the host CI log or artifact.
    os.environ["ANDESITE_NO_KVM"]="1"
    def deadline(*_):
        raise CaseDeadline()
    signal.signal(signal.SIGALRM,deadline)
    signal.signal(signal.SIGTERM,deadline)
    signal.alarm(14*60)
    try:
        with open(os.devnull,"w") as sink,contextlib.redirect_stdout(sink),contextlib.redirect_stderr(sink):
            if a.iso.is_symlink() or not a.iso.is_file(): raise ValueError()
            if subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],stderr=subprocess.DEVNULL).decode().strip()!=SOURCE:
                raise ValueError()
            with a.iso.open("rb") as fp:
                if hashlib.file_digest(fp,"sha256").hexdigest()!=ISO[a.image]: raise ValueError()
            with tempfile.TemporaryDirectory(prefix="andesite-reader-private-") as tmp:
                # All screenshots/serial/raw data live only here, never in artifacts.
                os.environ["ANDESITE_BUILD"]=tmp
                h=runpy.run_path(str(a.repo.resolve()/"tests/boot/run"))
                failure=h["Failure"]; reason="native-case-incomplete"
                ctx=h["Context"](str(a.iso.resolve()))
                host_observer.run_case(h["screen_reader"],ctx,Path(tmp),a.mode,report)
                reason="native-case-passed"
    except (Exception,CaseDeadline) as e:
        if reason!="input-unavailable": reason=outcome(e,report,failure)
        elif isinstance(e,CaseDeadline): reason="case-deadline"
    finally:
        signal.alarm(0)
    result=evidence(report,a.image,a.mode,reason,time.monotonic()-started)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x") as out: json.dump(result,out,indent=2);out.write("\n")
    print(json.dumps(result,sort_keys=True),flush=True)
    # Only a completed native pass returns zero, not the other mode, an observed
    # UI/owner match, a post-stop frame, or a separate audio control.
    native_pass=reason=="native-case-passed" and report.get("native_case")=="passed"
    diagnostic_complete=a.mode=="pristine" or result["observer_evidence"]=="stable-cue-sample"
    return 0 if native_pass and diagnostic_complete else 1

if __name__=="__main__":
    raise SystemExit(main())

