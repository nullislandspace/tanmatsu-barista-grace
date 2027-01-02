#!/usr/bin/env python3
"""Drive a TESTKIT=ON hardware build over the P4 debug console.

Usage:
  <IDF python> tools/hardware_run.py --out results/hardware/dual1.log \
      "PING; WAIT 500; ENTER; ..."

The port is found with tools/p4port.sh (never guessed). Commands are the
console verbs in main/console.c: PING, STATUS, UP, DOWN, ENTER, ESC, F1,
TYPE <text>, WAIT <ms>, EXIT. The app must already be running (`make run`
after `make flash`). All console output is written to --out; the script
waits for the timing lines it expects, then exits.
"""
import argparse
import os
import subprocess
import sys
import time

try:
    import serial
except ImportError:
    print("pyserial missing (run with the ESP-IDF python env)", file=sys.stderr)
    sys.exit(5)

HERE = os.path.dirname(os.path.abspath(__file__))


def check_console(url):
    res = subprocess.run([os.path.join(HERE, "p4port.sh"), "--check", url],
                         capture_output=True, text=True)
    if res.returncode != 0:
        raise SystemExit(f"{url}: {res.stderr.strip() or 'not the P4 console'}")


def open_console(url):
    check_console(url)
    port = serial.serial_for_url(url, baudrate=115200, timeout=1, do_not_open=True)
    port.open()
    port.rts = False
    port.dtr = False
    return port


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--timeout", type=int, default=180)
    ap.add_argument("script")
    args = ap.parse_args()
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    log = open(args.out, "w")
    url = subprocess.run([os.path.join(HERE, "p4port.sh")],
                         capture_output=True, text=True).stdout.strip()
    if not url:
        raise SystemExit("p4port.sh found no console (badge in debug mode?)")
    print(f"console: {url} -> {args.out}")
    deadline = time.time() + args.timeout
    port = None
    while time.time() < deadline and port is None:
        try:
            port = open_console(url)
        except Exception as exc:
            print(f"  connect retry: {exc}", file=sys.stderr)
            time.sleep(2)
    if port is None:
        raise SystemExit("could not open console")
    buf = bytearray()

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            chunk = port.read(max(1, port.in_waiting))
            if chunk:
                buf.extend(chunk)
                while b"\n" in buf:
                    line, _, rest = bytes(buf).partition(b"\n")
                    buf.clear(); buf.extend(rest)
                    text = line.decode("utf-8", errors="replace").rstrip("\r")
                    log.write(text + "\n"); log.flush()
                    if "READY" in text or "PONG" in text:
                        return True
            time.sleep(0.1)
        return False

    pump(15)
    for verb in args.script.split(";"):
        verb = verb.strip()
        if not verb:
            continue
        port.write((verb + "\n").encode())
        port.flush()
        time.sleep(0.2)
    # Let generation finish; keep reading until the log stops growing.
    quiet = 0
    while time.time() < deadline and quiet < 10:
        before = os.path.getsize(args.out)
        pump(3)
        if os.path.getsize(args.out) == before:
            quiet += 1
        else:
            quiet = 0
    try:
        port.close()
    except Exception:
        pass
    log.close()
    print(f"done: {args.out}")


if __name__ == "__main__":
    main()
