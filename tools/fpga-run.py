#!/usr/bin/env python3
"""Upload a .cmem program to the OR1300 BIOS over UART, start it and log its output.

Protocol (see soc/or1300/verilog/bios/c/bios.c):
  - the .cmem file is sent as-is; it ends with '#', to which the BIOS replies "Download: done"
  - the start command (default "$", see the BIOS help screen with "*h") then starts the
    loaded program ("Jumping to programm")
"""

import argparse
import sys
import time
from pathlib import Path

import serial

DOWNLOAD_DONE = b"Download: done"
JUMPING = b"Jumping to programm"
NO_PROGRAM = b"Error, no program loaded!"
# first line of the BIOS help screen, printed again when the program soft-resets the CPU
BIOS_BANNER = b"CS-473 System programming"


def log(msg):
    print(f"[fpga-run] {msg}", file=sys.stderr, flush=True)


def wait_for(port, token, timeout, echo=None):
    """Read until `token` is seen or timeout. Returns (found, bytes_read)."""
    buf = b""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        chunk = port.read(port.in_waiting or 1)
        if chunk:
            buf += chunk
            if echo:
                echo(chunk)
            if token in buf:
                return True, buf
    return False, buf


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmem", type=Path, help="program file (.cmem)")
    ap.add_argument("-p", "--port", default="/dev/ttyUSB1")
    ap.add_argument("-b", "--baud", type=int, default=115200)
    ap.add_argument("-l", "--log", type=Path, help="file to write the program output to")
    ap.add_argument("-i", "--idle", type=float, default=10.0,
                    help="stop after this many seconds without output (0 = never, stop with Ctrl-C)")
    ap.add_argument("-s", "--start", default="$", help="BIOS command that starts the program")
    args = ap.parse_args()

    data = args.cmem.read_bytes()

    try:
        port = serial.Serial(args.port, args.baud, bytesize=8, parity="N", stopbits=1,
                             timeout=0.1, xonxoff=False, rtscts=False, dsrdtr=False, exclusive=True)
    except serial.SerialException as e:
        log(f"cannot open {args.port}: {e}")
        log("is CuteCom (or another terminal) still connected to the port?")
        return 2

    with port:
        port.reset_input_buffer()

        # 1. check that the BIOS is listening: a lone '#' makes it answer "Download: done"
        port.write(b"#")
        ok, _ = wait_for(port, DOWNLOAD_DONE, 2.0)
        if not ok:
            log("no answer from the BIOS. A program is probably still running:")
            log("press the reset button on the board and try again.")
            return 1

        # 2. upload
        log(f"uploading {args.cmem} ({len(data)} bytes) to {args.port} ...")
        t0 = time.monotonic()
        port.reset_input_buffer()
        chunk = 1024
        for off in range(0, len(data), chunk):
            port.write(data[off:off + chunk])
            print(f"\r[fpga-run] {min(off + chunk, len(data)) * 100 // len(data):3d} %", end="",
                  file=sys.stderr, flush=True)
        port.flush()
        print(file=sys.stderr)

        ok, _ = wait_for(port, DOWNLOAD_DONE, 5.0)
        if not ok:
            log("upload finished but the BIOS did not report 'Download: done'")
            return 1
        log(f"download done in {time.monotonic() - t0:.1f} s")

        # 3. start the program
        port.write(args.start.encode())
        ok, buf = wait_for(port, JUMPING, 3.0)
        if not ok:
            if NO_PROGRAM in buf:
                log("BIOS says: no program loaded (bad .cmem?)")
            else:
                log(f"program did not start after sending {args.start!r} (check the BIOS help with '*h')")
            return 1
        log("program started" + (" - Ctrl-C to stop" if args.idle == 0 else
                                 f" - stops after {args.idle:g} s without output (Ctrl-C to stop earlier)"))

        # 4. collect the output
        logf = args.log.open("wb") if args.log else None
        if logf:
            log(f"logging to {args.log}")
        out = sys.stdout.buffer
        last = time.monotonic()
        pending = b""   # held back so the BIOS banner is never printed/logged half-way
        back_in_bios = False

        def emit(data):
            out.write(data)
            out.flush()
            if logf:
                logf.write(data)
                logf.flush()

        try:
            while args.idle == 0 or time.monotonic() - last < args.idle:
                chunk = port.read(port.in_waiting or 1)
                if not chunk:
                    continue
                last = time.monotonic()
                pending = (pending + chunk).replace(b"\r\n", b"\n")
                idx = pending.find(BIOS_BANNER)
                if idx >= 0:
                    # the program soft-reset the CPU back into the BIOS: stop here
                    emit(pending[:idx].rstrip(b"\n") + b"\n")
                    pending = b""
                    back_in_bios = True
                    break
                keep = len(BIOS_BANNER)
                if len(pending) > keep:
                    emit(pending[:-keep])
                    pending = pending[-keep:]
        except KeyboardInterrupt:
            pass
        finally:
            if pending:
                emit(pending)
            if logf:
                logf.close()
        print(file=sys.stderr)
        if back_in_bios:
            log("done - program reset the CPU, the board is ready for the next upload")
        else:
            log("done (no BIOS banner seen: press reset on the board before the next upload)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
