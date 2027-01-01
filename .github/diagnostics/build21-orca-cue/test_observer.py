import array
import hashlib
import io
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import types
import unittest
from unittest.mock import patch
from zipfile import ZipFile
from guest_observer import observe,NAMES,D,ROOT,PROP
import host_observer as host
import native_gate

class OrdinaryFailure(Exception): pass

class Clock:
    elapsed=0.
    def sleep(self,seconds): self.elapsed+=seconds
    def monotonic(self): return self.elapsed

class Vm:
    name="screen-reader"
    def __init__(self,path,start=(),prompt=(),pre=(),stop=(),stop_error=False):
        self.wav=path; self.start_samples=start; self.prompt_samples=prompt; self.pre=pre; self.stop=stop
        self.stop_error=stop_error; self.events=[]; self.f=None; self.screen_calls=0
    def put(self,seq):
        self.f.write(array.array("h",seq).tobytes()); self.f.flush()
    def command(self,which,**args):
        c=args["command-line"]; self.events.append("open" if c.startswith("wavcapture") else "stop")
        if c.startswith("wavcapture"):
            self.f=self.wav.open("w+b"); self.f.write(bytes(44)); self.put(self.pre)
        else:
            self.put(self.stop); self.f.close()
            if self.stop_error: raise OrdinaryFailure("monitor closed")
        return ""
    def start(self): self.events.append("toggle"); self.put(self.start_samples)
    def prompt(self): self.events.append("tab"); self.put(self.prompt_samples)
    def _screen(self,_):
        self.screen_calls+=1
        raise OSError("injected unrelated screenshot error")

def get_native(clock):
    def chk(ok,msg):
        if not ok: raise OrdinaryFailure(msg)
    gl=dict(native_gate.__dict__,time=clock,check=chk,say=lambda *_:None,SLOW=1)
    return types.FunctionType(native_gate.check_reader_output.__code__,gl,"check_reader_output",
        native_gate.check_reader_output.__defaults__,native_gate.check_reader_output.__closure__)

def exercise(**kwargs):
    results=[]
    for diagnostic in (False,True):
        with TemporaryDirectory() as d:
            path=Path(d)/"not-retained"; clock=Clock(); vm=Vm(path,**kwargs); native=get_native(clock); out={}
            try:
                if diagnostic: host.check(native,vm,path,vm.start,vm.prompt,host.State(),out)
                else: native(vm,path,vm.start,vm.prompt,discard=True)
                error=None
            except OrdinaryFailure as e: error=str(e)
            assert not path.exists()
            if diagnostic and error is None:
                assert vm.screen_calls==0, "extra QMP call after valid acceptance"
            results.append((error,vm.events,clock.elapsed,out))
    assert results[0][:3]==results[1][:3],results
    return results[1]

class Native(unittest.TestCase):
    def test_numeric_cue(self):
        err,ev,t,m=exercise(start=(1001,-1001))
        self.assertIsNone(err); self.assertEqual(m["max_native_postcue_peak"],1001)
    def test_passing_cue_never_touches_monitor_for_snapshot(self):
        err,ev,t,m=exercise(start=(2000,-2000));self.assertIsNone(err)
        self.assertNotIn("button_ring_deltas",m)
    def test_numeric_reprompt(self):
        err,ev,t,m=exercise(prompt=(1001,1001))
        self.assertIsNone(err); self.assertEqual(ev,["open","toggle","tab","stop"])
    def test_threshold_not_inclusive(self):
        err,ev,t,m=exercise(start=(1000,-1000))
        self.assertEqual(err,"screen-reader: no sound after the reader action")
    def test_silent_and_missing_focus(self):
        err,ev,t,m=exercise(); self.assertEqual(err,"screen-reader: no sound after the reader action")
        self.assertIsNone(m["button_ring_deltas"]); self.assertEqual(m["final_frames_beyond_visible_baseline"],0)
    def test_pre_cue_only_rejected(self):
        err,_,_,m=exercise(pre=(8000,-8000)); self.assertEqual(err,"screen-reader: no sound after the reader action")
        self.assertEqual(m["max_native_postcue_peak"],0)
    def test_stop_only_never_counts_as_gate(self):
        err,_,_,m=exercise(stop=(13000,-13000)); self.assertEqual(err,"screen-reader: no sound after the reader action")
        self.assertEqual(m["final_frames_beyond_visible_baseline"],1); self.assertEqual(m["max_native_postcue_peak"],0)
    def test_stop_failure_does_not_mask_original(self):
        self.assertEqual(exercise(stop_error=True)[0],"screen-reader: no sound after the reader action")
    def test_failed_stop_after_good_audio_is_still_failure(self):
        self.assertEqual(exercise(start=(3000,-3000),stop_error=True)[0],"monitor closed")

class SafeGuest(unittest.TestCase):
    def test_no_owner_no_contact(self):
        calls=[]
        def c(d,p,i,m,s,a):
            calls.append((d,m))
            self.assertEqual(d,D); self.assertEqual(m,"NameHasOwner"); return (False,)
        self.assertEqual(observe(c),[0,0,0,-1,-1,-1]); self.assertEqual(len(calls),3)
    def test_allowlisted_unique_owner_and_fields(self):
        srv=":1.32"; calls=[]
        def c(d,p,i,m,s,a):
            calls.append((d,m))
            if d==D: return (True,) if m=="NameHasOwner" else (srv,)
            self.assertEqual(d,srv)
            if m=="GetVersion": self.assertEqual(i,NAMES[2]); return ("51.2 (rev pinned)",)
            self.assertEqual((p,i,m),(ROOT+"/SpeechManager",PROP,"Get")); self.assertIn(a[1],("SpeechIsEnabled","SpeechIsMuted"))
            return (a[1]=="SpeechIsEnabled",)
        self.assertEqual(observe(c),[1,1,1,1,1,0]); self.assertEqual(len(calls),7)
    def test_owner_race_and_method_timeout_unknown(self):
        def c(d,p,i,m,s,a):
            if m=="NameHasOwner": return (True,)
            if m=="GetNameOwner": raise TimeoutError()
            raise AssertionError("wrong destination")
        self.assertEqual(observe(c),[1,1,1,-1,-1,-1])
    def test_wrong_version_and_absent_muted(self):
        def c(d,p,i,m,s,a):
            if m=="NameHasOwner": return (True,)
            if m=="GetNameOwner": return (":1.1",)
            if m=="GetVersion": return ("not recorded",)
            if a[1]=="SpeechIsEnabled": return (False,)
            raise TimeoutError()
        self.assertEqual(observe(c),[1,1,1,0,0,-1])
    def test_numeric_schema_limits(self):
        st=host.State(); good=[0,0,0,0,0,0,0,-1,-1,-1]
        for bad in [good+[1],good[:-1]+["sentinel private data"],good[:-1]+[True],good[:-1]+[7],[1,4,0,3]+good[4:]]:
            self.assertFalse(st.store(bad))
        self.assertEqual(st.rows,[]); self.assertFalse(st.armed.is_set())
        for _ in range(16): self.assertTrue(st.store(good.copy()))
        self.assertFalse(st.store(good)); self.assertTrue(st.armed.is_set())
    def test_live_script_uses_nonactivating_calls(self):
        import ast
        tree=ast.parse(Path(__file__).with_name("guest_observer.py").read_text())
        actual=[node for node in ast.walk(tree) if isinstance(node,ast.Call) and isinstance(node.func,ast.Attribute) and node.func.attr=="call_sync"]
        self.assertEqual(len(actual),1)
        self.assertEqual(ast.unparse(actual[0].args[6]),"Gio.DBusCallFlags.NO_AUTO_START")
        self.assertEqual(ast.literal_eval(actual[0].args[7]),250)

@unittest.skipUnless(os.environ.get("ANDESITE_EVIDENCE_DIR"), "archived local pixel evidence not supplied")
class ArchivedPixels(unittest.TestCase):
    def test_three_existing_welcomes_and_successful_focus(self):
        # Only public, synthetic welcome screenshots; never read a WAV or a login screen.
        from PIL import Image
        a=Path(os.environ["ANDESITE_EVIDENCE_DIR"])
        def get(zipname,suffix):
            with ZipFile(a/zipname) as z:
                data=z.read(next(x for x in z.namelist() if x.endswith("screen-reader/"+suffix+".png")))
            with Image.open(io.BytesIO(data)) as im:
                RGB=im.convert("RGB"); return host.bands(*RGB.size,RGB.tobytes())
        digest,before=get("build21-reader-review/build19-desktop-evidence.zip","welcome")
        self.assertEqual(digest,host.WELCOME)
        for z in ("andesite-21-desktop-evidence.zip","andesite-21-retest-evidence.zip"):
            other,ring=get(z,"welcome"); self.assertEqual(other,digest); self.assertEqual(host.ring_delta(before,ring),[0,0])
        _,after=get("build21-reader-review/build19-desktop-evidence.zip","spoken-to")
        self.assertEqual(host.ring_delta(before,after),[1812,0])


class Preparation(unittest.TestCase):
    class Sock:
        def __init__(self): self.t=180.
        def gettimeout(self): return self.t
        def settimeout(self,t): self.t=t
    def test_setup_is_bounded_pre_gate_and_shell_parses(self):
        import subprocess,shutil
        from types import SimpleNamespace
        clock=Clock(); st=host.State(); st.armed.set()
        vm=SimpleNamespace(qmp=self.Sock(),keys=[],typed=[])
        vm.key=lambda *n:vm.keys.append(n)
        vm.type=lambda c:(vm.typed.append(c),clock.sleep(.3))
        vm._screen=lambda n:(1280,800,b"")
        srv=SimpleNamespace(url="http://10.0.2.2:5000/"+"0"*24,digest="a"*64)
        with patch.object(host,"time",clock),patch.object(host,"bands",return_value=(host.WELCOME,None)):
            self.assertTrue(host.prepare(vm,6,srv,st))
        self.assertEqual(vm.keys,[("meta_l","ret")]); self.assertEqual(vm.qmp.gettimeout(),180.)
        for sh in ("bash","dash"):
            if shutil.which(sh): subprocess.run([sh,"-n","-c","".join(vm.typed)],check=True)
        self.assertLess(clock.elapsed,192)
    def test_bad_baseline_no_terminal_and_no_native_cue(self):
        from types import SimpleNamespace
        vm=SimpleNamespace(qmp=self.Sock(),_screen=lambda n:(0,0,b""))
        self.assertFalse(host.prepare(vm,1,None,host.State())); self.assertEqual(vm.qmp.gettimeout(),180.)
    def test_qmp_preflight_timeout_is_inconclusive(self):
        from types import SimpleNamespace
        def dead(n): raise TimeoutError()
        vm=SimpleNamespace(qmp=self.Sock(),_screen=dead)
        self.assertFalse(host.prepare(vm,6,None,host.State())); self.assertEqual(vm.qmp.gettimeout(),180.)
    def test_unrecognized_image_cannot_boot(self):
        from types import SimpleNamespace
        def screen_reader(*a): self.fail("must not boot")
        with TemporaryDirectory() as td:
            p=Path(td)/"not-an-iso"; p.write_text("fixture")
            with self.assertRaisesRegex(ValueError,"unrecognized"):
                host.run_case(screen_reader,SimpleNamespace(iso=p,desktop=True),td,"observed",{})
    def test_unknown_vm_size_or_competing_case_rejected(self):
        from types import SimpleNamespace
        def screen_reader(*a): self.fail("must not boot")
        def other(*a): self.fail("must not boot")
        with self.assertRaisesRegex(ValueError,"live-only"):
            host.run_case(other,None,None,"pristine",{})
        with self.assertRaisesRegex(ValueError,"default Desktop"):
            host.run_case(screen_reader,SimpleNamespace(desktop=True,vm_size="x"),None,"observed",{})


class Driver(unittest.TestCase):
    def test_parallel_bounded_post_store_and_off_preflight(self):
        from concurrent.futures import ThreadPoolExecutor
        state=host.State()
        for row in ([0,0,0,0,-1,0,0,-1,-1,-1],[0,0,0,0,1,0,0,-1,-1,-1]):
            self.assertTrue(state.store(row));self.assertFalse(state.armed.is_set())
        good=[0,0,0,0,0,0,0,-1,-1,-1]
        with ThreadPoolExecutor(max_workers=8) as tp:
            accepts=list(tp.map(state.store,[good]*32))
        self.assertEqual(sum(accepts),14);self.assertEqual(len(state.rows),16)
        good[4]=99
        self.assertTrue(state.armed.is_set());self.assertEqual(state.rows[-1][4],0)
    def test_driver_does_not_emit_raw_or_other_diagnostics(self):
        import cue_driver
        bad=[1,3,1,3,1,1,1,1,0,"secret"]
        crossing=[1,5,1,6,1,1,1,1,0,0]
        r=cue_driver.evidence(dict(native_case="failed",samples=[bad,crossing],preflight_restored=True,
            exception="private exception",max_native_postcue_peak="private data",prompts=5000),
            "21","observed","no-sound-after-reader-action",10)
        self.assertEqual(r["samples"],[crossing]);self.assertIsNone(r["prompts"]);self.assertIsNone(r["max_native_postcue_peak"])
        self.assertEqual(r["observer_evidence"],"no-stable-cue-sample")
        self.assertNotIn("private",json.dumps(r));self.assertNotIn("secret",json.dumps(r))
    def test_stable_negative_readiness_still_valid_observation_not_acceptance(self):
        import cue_driver
        row=[1,0,1,0,1,0,0,-1,-1,-1]
        r=cue_driver.evidence(dict(native_case="failed",samples=[row],preflight_restored=True),
            "21","observed","no-sound-after-reader-action",10)
        self.assertEqual(r["observer_evidence"],"stable-cue-sample")
        self.assertTrue(r["not_release_acceptance"]);self.assertEqual(r["native_case"],"failed")
    def test_case_deadline_and_original_failure_fixed_categories(self):
        import cue_driver
        self.assertEqual(cue_driver.outcome(cue_driver.CaseDeadline(),{},OrdinaryFailure),"case-deadline")
        self.assertEqual(cue_driver.outcome(OrdinaryFailure("screen-reader: no sound after the reader action"),{},OrdinaryFailure),"no-sound-after-reader-action")
        self.assertEqual(cue_driver.outcome(OrdinaryFailure("not exported"),{},OrdinaryFailure),"other-native-failure")

if __name__=="__main__": unittest.main(verbosity=2)

