#!/usr/bin/env python3
"""Send commands to PicoBoy's USB serial console and print what comes back.
usage: serial_cmd.py [--wait SECONDS] [--port /dev/ttyACM0] "cmd1" "cmd2" ...
A command of the form "sleep:N" just waits N seconds while printing output."""
import argparse, glob, sys, time
import serial

ap = argparse.ArgumentParser()
ap.add_argument('--port', default=None)
ap.add_argument('--wait', type=float, default=1.0, help='seconds to keep reading after each command')
ap.add_argument('cmds', nargs='*')
a = ap.parse_args()
port = a.port or (sorted(glob.glob('/dev/ttyACM*')) or [None])[0]
if not port:
    sys.exit('no /dev/ttyACM* port')
s = serial.Serial(port, 115200, timeout=0.05)


def pump(sec):
    end = time.time() + sec
    while time.time() < end:
        d = s.read(4096)
        if d:
            sys.stdout.write(d.decode('utf-8', 'replace'))
            sys.stdout.flush()


pump(0.3)
for c in a.cmds:
    if c.startswith('sleep:'):
        pump(float(c[6:]))
        continue
    s.write((c + '\r').encode())
    pump(a.wait)
