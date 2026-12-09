"""Write the Muse SDK token to the StopWatch over serial (same protocol as the official web flasher).

Usage: python3 set_token.py PORT
The token is typed in with no echo and is not saved to a file or the log.
"""
import getpass
import sys
import time

import serial

port = sys.argv[1]
token = getpass.getpass("Paste your SDK token (mgst_…) and press Enter: ").strip()
if not token.startswith("mgst_"):
    sys.exit("The token should start with mgst_.")

with serial.Serial(port, 115200, timeout=0.2) as s:
    time.sleep(0.5)
    s.reset_input_buffer()
    s.write(f"\n>sdk_token={token}\n".encode())
    s.flush()
    deadline = time.time() + 15
    buf = b""
    while time.time() < deadline:
        buf += s.read(256)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode(errors="replace").strip()
            if "@sdk_token ok" in line:
                print("✓ Token saved. The device restarts.")
                sys.exit(0)
            if "@sdk_token error" in line:
                sys.exit("✗ The device rejected it: " + line.split("@sdk_token", 1)[1].strip())
sys.exit("✗ No reply. Check that the device is running and try again.")
