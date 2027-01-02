import os, subprocess, time
run="/run/user/1000"
cfg="""<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path=/run/sysbus</listen><auth>EXTERNAL</auth><policy context="default"><allow user="*"/><allow own="*"/><allow send_type="method_call"/><allow send_type="signal"/><allow send_requested_reply="true"/><allow receive_type="method_call"/><allow receive_type="method_return"/><allow receive_type="error"/><allow receive_type="signal"/></policy></busconfig>"""
open("/run/b.conf","w").write(cfg)
B="unix:path=/run/sysbus"
b=subprocess.Popen(["dbus-daemon","--config-file=/run/b.conf","--nofork"]); time.sleep(.5)
subprocess.run("sed -i s/^wheel:.*/wheel:x:10:test/ /etc/group",shell=True)
os.makedirs("/etc/andesite",exist_ok=True); open("/etc/andesite/live","w").close()
print(subprocess.run("grep wheel /etc/group; id test",shell=True,capture_output=True,text=True).stdout)
d=subprocess.Popen([os.environ.get("DAEMON","/root/andesited"),"--session"],env=dict(PATH="/usr/bin",DBUS_SESSION_BUS_ADDRESS=B),stderr=open("/tmp/dlog","w"))
u=dict(user=1000,group=1000,extra_groups=[])
env=dict(PATH="/usr/bin",HOME="/home/test",XDG_RUNTIME_DIR=run,WLR_BACKENDS="headless",WLR_RENDERER="pixman",WLR_LIBINPUT_NO_DEVICES="1")
env["WLR_XWAYLAND"]="/usr/bin/Xwayland"
lab=subprocess.Popen(["labwc","-s","sh -c 'echo $DISPLAY > /run/user/1000/d'"],env=env,stderr=open("/tmp/lab","w"),**u)
time.sleep(3)
D=open(run+"/d").read().strip(); print("display",D)
code="""
import socket,struct,sys
s=socket.socket(socket.AF_UNIX); s.connect('/tmp/.X11-unix/X'+sys.argv[1]); s.send(struct.pack('<BxHHHHxx',0x6c,11,0,0,0))
r=s.recv(8); print('setup',r); n=struct.unpack('<H',r[6:8])[0]*4; b=b''
while len(b)<n: b+=s.recv(n-len(b))
if r[0]!=1: print(b)
a=b'localuser\\0root'; pad=(4-len(a)%4)%4
s.send(struct.pack('<BBHBxH',109,0,2+(len(a)+pad)//4,5,len(a))+a+bytes(pad)+struct.pack('<BxH',43,1)); print('reply',s.recv(32))
"""
print(subprocess.run(["python3","-c",code,D.strip(":")],capture_output=True,text=True,**u))
p=subprocess.run([os.environ.get("PKEXEC","/home/live/pkexec-t"),"/usr/sbin/gparted"],env=env|dict(DISPLAY=D,WAYLAND_DISPLAY="wayland-0",DBUS_SYSTEM_BUS_ADDRESS=B),capture_output=True,text=True,**u)
print("pkexec",p.returncode,p.stderr[-500:])
for i in range(6):
    time.sleep(1); print(i, subprocess.run("pgrep -a gpartedbin",shell=True,capture_output=True,text=True).stdout.strip())
subprocess.run(["grim","/tmp/gp2.png"],env=env|{"WAYLAND_DISPLAY":"wayland-0"},**u)
print(open("/tmp/dlog").read()[-1500:])
print(open("/run/andesite/gparted.log").read()[-2500:])
subprocess.run("pkill gpartedbin",shell=True); d.kill(); lab.kill(); b.kill()
os.unlink("/etc/andesite/live")
