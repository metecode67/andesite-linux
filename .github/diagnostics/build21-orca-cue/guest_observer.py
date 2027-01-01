"""Disposable, live-only diagnostic: never collect input, utterance text, or audio."""
import json
import os
import re
import sys
import time
import urllib.request

NAMES = ("org.freedesktop.a11y.Manager","org.gnome.Orca.KeyboardMonitor","org.gnome.Orca1.Service")
ROOT = "/org/gnome/Orca1/Service"
MODULE = "org.gnome.Orca1.SpeechManager"
PROP = "org.freedesktop.DBus.Properties"
D = "org.freedesktop.DBus"
DP = "/org/freedesktop/DBus"

def observe(call):
    # 1=positive, 0=definite negative, -1=unavailable/error. Use the unique
    # owner for version/properties; never issue an activating well-known call.
    result = [-1] * 6
    for i, name in enumerate(NAMES):
        try:
            value = call(D,DP,D,"NameHasOwner","(s)",(name,))[0]
            if type(value) is bool: result[i] = int(value)
        except Exception: pass
    if result[2] != 1: return result
    try:
        unique = call(D,DP,D,"GetNameOwner","(s)",(NAMES[2],))[0]
        if not isinstance(unique,str) or not re.fullmatch(r":[0-9]+\.[0-9]+",unique): return result
    except Exception: return result
    try:
        version = call(unique,ROOT,NAMES[2],"GetVersion",None,())[0]
        if isinstance(version,str): result[3] = int(version == "51.2" or version.startswith("51.2 (rev "))
    except Exception: pass
    for i, prop in enumerate(("SpeechIsEnabled","SpeechIsMuted"),4):
        try:
            b = call(unique,ROOT+"/SpeechManager",PROP,"Get","(ss)",(MODULE,prop))[0]
            if type(b) is bool: result[i] = int(b)
        except Exception: pass
    return result

def bounded_http(base, suffix, data=None):
    req = urllib.request.Request(base+suffix,data=(None if data is None else json.dumps(data).encode("ascii")))
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(req,timeout=.8) as reply:
        if reply.status != 200: raise ValueError()
        return reply.read(64)
        
def main(base):
    # This is not a probe for unrelated machines or another user's session.
    if not re.fullmatch(r"http://10\.0\.2\.2:[0-9]{1,5}/[0-9a-f]{24}",base) or not os.getenv("DBUS_SESSION_BUS_ADDRESS"):
        return 2
    from gi.repository import Gio, GLib
    bus = Gio.bus_get_sync(Gio.BusType.SESSION,None)
    def call(dest,path,iface,method,sig,args):
        params = GLib.Variant(sig,args) if sig else None
        return bus.call_sync(dest,path,iface,method,params,None,
                Gio.DBusCallFlags.NO_AUTO_START,250,None).unpack()
    # First preflight sample arms the observer; don't fill the sample budget while
    # the original quiet baseline runs. Later samples do not block host cues.
    deadline=time.monotonic()+850
    first=None; before=False; count=0; errors=0
    schedule=(0,.75,2,4,8,16,32,64,128,256,352)
    while time.monotonic()<deadline and count<16:
        try:
            p,n=map(int,bounded_http(base,"/phase").split())
            if p==2: return 0
            if p not in (0,1) or not 0<=n<=4096: return 2
            now=time.monotonic()
            if p==1 and first is None: first=now
            wanted = (p==0 and not before) or (p==1 and count-int(before)<len(schedule)
                and now-first >= schedule[count-int(before)])
            if wanted:
                bits=observe(call)
                p2,n2=map(int,bounded_http(base,"/phase").split())
                bounded_http(base,"/s",[p,n,p2,n2,*bits])
                if p==0: before=True
                count+=1
            errors=0
        except Exception:
            errors+=1
            if errors>=8: return 3
        time.sleep(.35 if first is None or time.monotonic()-first<8 else 1.5)
    return 0
    
if __name__=="__main__":
    try: sys.exit(main(sys.argv[1]))
    except Exception: sys.exit(3)

