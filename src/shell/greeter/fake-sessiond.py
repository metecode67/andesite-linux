#!/usr/bin/env python3
"""A stand-in for andesite-sessiond, to look at the greeter on a developer's
machine. Set ANDESITE_SESSIOND_SOCKET to the same path. Password: test"""
import os
import socket
import sys

SESSIOND_MAX = 65536
MAX_FIELDS = 16

path = sys.argv[1]
if os.path.exists(path):
    os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
s.bind(path)
s.listen(1)
users = ["ada", "Ada Lovelace", "1000", "", "password", "guest", "Guest", "1001", "", "none"]


def error(message):
    return ["error", message]


def handle(data):
    if not data or len(data) > SESSIOND_MAX or not data.endswith(b"\0"):
        return error("Malformed request.")
    try:
        fields = data.decode("utf-8").split("\0")[:-1]
    except UnicodeDecodeError:
        return error("Malformed request.")
    if len(fields) > MAX_FIELDS:
        return error("Malformed request.")
    command = fields[0]
    print("sessiond:", command, flush=True)
    if command == "users" and len(fields) == 1:
        return ["ok"] + users
    if command == "status" and len(fields) == 1:
        return ["ok", os.environ.get("FAKE_STATUS", ""), "ada", "andesite"]
    if command in ("login", "setup-done") and len(fields) == (4 if command == "login" else 7):
        if fields[2] != "test":
            return error("The password is wrong. Please try again.")
        return ["ok"]
    if command in ("poweroff", "reboot", "suspend") and len(fields) == 1:
        return ["ok"]
    return error("Unknown request.")


def encode(reply):
    return b"".join(field.encode("utf-8") + b"\0" for field in reply)


while True:
    client, _ = s.accept()
    with client:
        while True:
            try:
                data = client.recv(SESSIOND_MAX + 1)
            except OSError:
                break
            if not data:
                break
            reply = encode(handle(data))
            try:
                client.send(reply)
            except OSError:
                break
