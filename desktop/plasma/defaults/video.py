"""Ask PocketLinux to play a local file from Dolphin using Android's media stack."""
import os
import socket
import sys

name = os.path.realpath(sys.argv[1])
if not name.startswith(("/root/", "/mnt/phone/")) or not os.path.isfile(name):
    sys.exit("Choose a video in your home directory or the mounted phone storage")
if any(ord(c) < 32 for c in name):
    sys.exit("Unsupported file name")
with socket.socket(socket.AF_UNIX) as link:
    link.settimeout(2)
    link.connect("/run/pocket/control.sock")
    link.sendall(b"video " + name.encode("utf-8") + b"\n")
