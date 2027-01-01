"""Private, live-only diagnostic overlay. Not an acceptance test or workflow.

Use a fresh pinned guest; see README. No QMP command or guest RPC is issued
in a cue callback. No independent control is permitted to turn silence green.
"""
import hashlib
import http.server
import json
import os
from pathlib import Path
import secrets
import threading
import time
import types

WELCOME = "d967ee1af005fcb112e0d9640190b865cc93cc70715688d52e1ac5b6a79d18f1"
RECTS = ((649,428,937,613),(343,428,631,613))  # Install, Try in these 1280x800 ISOs
def bands(w,h,pixels):
    if (w,h,len(pixels))!=(1280,800,1280*800*3): return None,None
    digest=hashlib.sha256()
    for y in range(95,690): digest.update(pixels[3*(y*w+240):3*(y*w+1040)])
    def ring(r):
        x,y,X,Y=r
        return b"".join(pixels[3*(row*w+lo):3*(row*w+hi)] for row in range(y,Y)
            for lo,hi in (((x,X),) if row<y+4 or row>=Y-4 else ((x,x+4),(X-4,X))))
    return digest.hexdigest(),tuple(ring(r) for r in RECTS)

def ring_delta(a,b):
    if a is None or b is None: return None
    def count(u,v):
        if len(u)!=len(v) or len(u)%3: raise ValueError()
        return sum(max(abs(u[i+j]-v[i+j]) for j in range(3))>=16 for i in range(0,len(u),3))
    return [count(u,v) for u,v in zip(a,b)]

def validate(row):
    if not isinstance(row,list) or len(row)!=10 or not all(type(x) is int for x in row): return False
    p,n,P,N,*bits=row
    return p in (0,1) and P in (0,1,2) and p<=P and 0<=n<=N<=4096 and all(x in (-1,0,1) for x in bits)

class State:
    def __init__(self):
        self.phase=self.prompts=0; self.rows=[]; self.armed=threading.Event(); self.lock=threading.Lock()
    def store(self,row):
        with self.lock:
            if validate(row) and len(self.rows)<16:
                # No strings, PIDs, D-Bus addresses, screenshot, keys or speech content.
                self.rows.append(row[:])
                # Only genuine, stable "reader off" preflight can arm.
                if row[:7]==[0,0,0,0,0,0,0]: self.armed.set()
                return True
            return False

def gate(native,vm,wav,start,prompt,state,metrics):
    """Use unchanged 19/21 gate bytecode; copy globals, never patch live modules."""
    g=dict(native.__globals__)
    true_peak=g["audio_peak"]
    dup=None; before=None; peak=None; consumed=0
    def audio(stream):
        nonlocal dup,before,peak,consumed
        # The native primitive consumes and validates samples exactly once.
        p=true_peak(stream)
        try:
            if dup is None: dup=os.dup(stream.fileno())
            if state.phase==0: before=max(0,os.fstat(dup).st_size-44)
            else:
                peak=p if peak is None else max(peak,p)
                consumed+=1
        except (ValueError,OSError): pass
        return p
    g["audio_peak"]=audio
    copy=types.FunctionType(native.__code__,g,native.__name__,native.__defaults__,native.__closure__)
    copy.__kwdefaults__=native.__kwdefaults__
    def begin():
        # Only assignments before the exact original action; no guest wait/IO.
        state.phase=1
        return start()
    def again():
        state.prompts+=1
        return prompt()
    try: return copy(vm,wav,begin,again,discard=True)  # unlinks after open; predicate unmodified
    finally:
        state.phase=2
        metrics.update({"prompts":state.prompts,"max_native_postcue_peak":peak,
            "postcue_polls":consumed,"final_frames_beyond_visible_baseline":None})
        if dup is not None:
            try:
                final=max(0,os.fstat(dup).st_size-44)
                if before is not None and final>=before:
                    metrics["final_frames_beyond_visible_baseline"]=(final-before)//4
            except (ValueError,OSError): pass
            finally:
                try: os.close(dup)
                except OSError: pass

class Server:
    def __init__(self,guest,state):
        token=secrets.token_hex(12); self.digest=hashlib.sha256(guest).hexdigest()
        class Handler(http.server.BaseHTTPRequestHandler):
            def setup(self):
                super().setup(); self.connection.settimeout(1.2)
            def log_message(self,*args): pass
            def reply(self,status,data=b""):
                self.send_response(status); self.send_header("Content-Length",str(len(data))); self.end_headers()
                if data: self.wfile.write(data)
            def do_GET(self):
                if self.path=="/"+token+"/src": return self.reply(200,guest)
                if self.path=="/"+token+"/phase":
                    return self.reply(200,f"{state.phase} {state.prompts}".encode("ascii"))
                self.reply(404)
            def do_POST(self):
                if self.path!="/"+token+"/s": return self.reply(404)
                try:
                    n=int(self.headers.get("Content-Length","0"))
                    if not 1<=n<=96: return self.reply(400)
                    row=json.loads(self.rfile.read(n))
                    if not state.store(row): return self.reply(400)
                    self.reply(200)
                except (ValueError,UnicodeError): self.reply(400)
        class Bound(http.server.ThreadingHTTPServer):
            daemon_threads=True
            def handle_error(self,*args): pass
        self.server=Bound(("127.0.0.1",0),Handler); self.url=f"http://10.0.2.2:{self.server.server_port}/{token}"
    def __enter__(self):
        threading.Thread(target=self.server.serve_forever,daemon=True).start()
        return self
    def __exit__(self,*args):
        self.server.shutdown(); self.server.server_close()

def prepare(vm,slow,server,state):
    """ONLY on a separate instrumented repeat, before the native capture starts.

    Terminal setup is disclosed. Failure to restore the exact reference frame or
    obtain an owner-only pre-sample invalidates this repeat; it cannot affect
    the untouched original gate leg. Never call this on installed/password VMs.
    """
    deadline=time.monotonic()+max(45,32*slow)  # setup only, including emulated typing
    prior=vm.qmp.gettimeout()
    def step(fn,*args):
        left=deadline-time.monotonic()
        if left<=0: raise TimeoutError()
        vm.qmp.settimeout(min(2.0*slow,left,prior if prior is not None else left))
        return fn(*args)
    try:
        if bands(*step(vm._screen,"obs-before"))[0]!=WELCOME: return False
        step(vm.key,"meta_l","ret"); time.sleep(4*slow)
        cmd=(f"p=$(mktemp); if curl -fsS --max-time 12 {server.url}/src -o $p && "
             f"printf '%s  %s\\n' {server.digest} \"$p\" | sha256sum -c - >/dev/null; then "
             f"nohup python3 -B $p {server.url} </dev/null >/dev/null 2>&1 & fi; exit\n")
        for char in cmd: step(vm.type,char)
        while time.monotonic()<deadline:
            if state.armed.is_set() and bands(*step(vm._screen,"obs-focus-restore"))[0]==WELCOME: return True
            time.sleep(.5)
    except (OSError,ValueError): pass
    finally: vm.qmp.settimeout(prior)
    return False


def saved_band(path):
    from PIL import Image
    if not path.is_file(): path=path.with_suffix(".ppm")
    with Image.open(path) as im:
        if im.size!=(1280,800): raise ValueError()
        image=im.convert("RGB"); return bands(*image.size,image.tobytes())[1]

def check(native,vm,wav,start,prompt,state,metrics):
    """Do not perturb a passing cue or the remaining native assertions."""
    try: return gate(native,vm,wav,start,prompt,state,metrics)
    except Exception:
        # Original gate already failed and will exit this VM. Only now is
        # it safe to risk a monitor timeout. Never add QMP calls on success.
        try:
            socket=getattr(vm,"qmp",None)
            prior=socket.gettimeout() if socket else None
            try:
                if socket: socket.settimeout(min(2.,prior) if prior is not None else 2.)
                _,latest=bands(*vm._screen("obs-postcue"))
            finally:
                if socket: socket.settimeout(prior)
            metrics["button_ring_deltas"]=ring_delta(saved_band(vm.dir/"welcome.png"),latest)
        except Exception: metrics["button_ring_deltas"]=None
        raise

def run_case(original,ctx,work,mode,report):
    """Wrap ONLY native live screen_reader. No workflow, no downloader, no release."""
    if original.__name__!="screen_reader" or mode not in ("pristine","observed"):
        raise ValueError("live-only observer")
    if not ctx.desktop or getattr(ctx,"vm_size",None) is not None: raise ValueError("default Desktop VM only")
    by_sha={
        "62f9c69b8b001a4202a4dffa76a5dd7ff9c070e7f8134b80c17055df49dd8d2c":"19",
        "e90412e23023f7ee297071665870f9b60e166905ab0a632817e7bb4c70ee29a3":"21",
    }
    with open(ctx.iso,"rb") as fd: sha=hashlib.file_digest(fd,"sha256").hexdigest()
    if sha not in by_sha: raise ValueError("unrecognized Desktop image")
    report.update(image=by_sha[sha],mode=mode,native_case="not-completed")
    state=State()
    g=dict(original.__globals__); native=g["check_reader_output"]
    class PreparationUnavailable(Exception): pass
    def invoke(vm,wav,start,prompt):
        if vm.name!="screen-reader": raise ValueError("wrong VM")
        if mode=="pristine": return check(native,vm,wav,start,prompt,state,report)
        # This is strictly a separate observed repeat, never the pristine result.
        guest=Path(__file__).with_name("guest_observer.py").read_bytes()
        with Server(guest,state) as srv:
            if not prepare(vm,g["SLOW"],srv,state):
                report["preflight_restored"]=False
                raise PreparationUnavailable()
            report["preflight_restored"]=True
            try: return check(native,vm,wav,start,prompt,state,report)
            finally:
                with state.lock: report["samples"]=list(state.rows)  # bounded numeric only
    g["check_reader_output"]=invoke
    instrumented=types.FunctionType(original.__code__,g,original.__name__,original.__defaults__,original.__closure__)
    instrumented.__kwdefaults__=original.__kwdefaults__
    try: result=instrumented(ctx,work)
    except PreparationUnavailable:
        report["native_case"]="diagnostic-preflight-unavailable"; raise
    except BaseException:
        report["native_case"]="failed"; raise  # caller retains original text/exit, but doesn't publish logs
    else:
        report["native_case"]="passed"; return result
    finally:
        # Native saved spoken-to already, before the process/shutdown checks.
        # Compare after the test exits, with no dependency on a live monitor.
        if "button_ring_deltas" not in report:
            try:
                d=Path(work)/"screen-reader"
                report["button_ring_deltas"]=ring_delta(saved_band(d/"welcome.png"),saved_band(d/"spoken-to.png"))
            except Exception: report["button_ring_deltas"]=None

