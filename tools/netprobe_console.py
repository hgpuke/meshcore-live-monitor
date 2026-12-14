#!/usr/bin/env python3
"""Use the diagnostic USB commands while saving the complete serial log."""

import argparse
from datetime import datetime
from pathlib import Path
import queue
import re
import sys
import termios
import threading

import serial


COMMANDS = ("net ping", "net dns", "net tcp")
ANSI = re.compile(rb"\x1b\[[0-9;]*m")
REPLY = re.compile(
    rb"netdiag: (?:PING |DNS (?:host=|IPv4\[|no IPv4)|TCP |Network probe )"
)
END = (
    "Network probe finished",
    "Network probe busy",
    "Network probe unavailable",
    "Network probe could not allocate",
)


def read_serial(port, logfile, replies, stop):
    pending = b""
    try:
        while not stop.is_set():
            data = port.read(min(port.in_waiting, 4096) or 1)
            if not data:
                continue
            logfile.write(data)
            lines = (pending + data).split(b"\n")
            pending = lines.pop()
            for line in lines:
                line = ANSI.sub(b"", line)
                if REPLY.search(line):
                    replies.put(line.decode(errors="replace").strip())
    except OSError as error:
        replies.put(error)


def commands(port, replies):
    while True:
        command = input("netdiag> ").strip()
        if command in ("exit", "quit"):
            return
        if not command:
            continue
        if command not in COMMANDS:
            print("  ".join(COMMANDS), " exit")
            continue
        port.write(command.encode("ascii") + b"\n")
        while True:
            try:
                reply = replies.get(timeout=60)
            except queue.Empty:
                print("Inget provsvar inom 60 sekunder. Hela loggen finns kvar.")
                break
            if isinstance(reply, OSError):
                raise reply
            print(reply, flush=True)
            if any(f"netdiag: {end}" in reply for end in END):
                break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--log", type=Path, default=Path("logs") /
                        datetime.now().strftime("wifi-diagnostik-%Y%m%d-%H%M%S.log"))
    args = parser.parse_args()

    port = serial.Serial(baudrate=115200, timeout=0.2, write_timeout=1, exclusive=True)
    port.dtr = port.rts = False
    port.port = args.port
    try:
        with port:
            config = termios.tcgetattr(port.fileno())
            config[2] &= ~termios.HUPCL
            termios.tcsetattr(port.fileno(), termios.TCSANOW, config)
            args.log.parent.mkdir(parents=True, exist_ok=True)
            with args.log.open("xb", buffering=0) as logfile:
                print(f"Logg sparas i {args.log}")
                print("net ping  net dns  net tcp  exit")
                replies, stop = queue.Queue(), threading.Event()
                reader = threading.Thread(target=read_serial, args=(port, logfile, replies, stop))
                reader.start()
                try:
                    commands(port, replies)
                finally:
                    stop.set()
                    reader.join()
    except (EOFError, KeyboardInterrupt):
        print()
    except OSError as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
