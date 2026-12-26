#!/usr/bin/env python3
"""A stand-in for andesite-sessiond, to look at the greeter on a developer's
machine. Set ANDESITE_SESSIOND_SOCKET to the same path. Password: test"""
import os
import socket
import sys
path = sys.argv[1]
if os.path.exists(path):
    os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
s.bind(path)
s.listen(1)
users = ["ada", "Ada Lovelace", "1000", "", "password", "guest", "Guest", "1001", "", "none"]
while True:
    c, _ = s.accept()
    while d := c.recv(65536):
        a = d.decode().split("\0")[:-1]
        print("sessiond:", a[0], flush=True)
        if a[0] == "users":
            r = ["ok"] + users
        elif a[0] == "status":
            r = ["ok", os.environ.get("FAKE_STATUS", ""), "ada", "andesite"]
        elif a[0] in ("login", "setup-done") and a[2] != "test":
            r = ["error", "The password is wrong. Please try again."]
        else:
            r = ["ok"]
        c.send("".join(x + "\0" for x in r).encode())
