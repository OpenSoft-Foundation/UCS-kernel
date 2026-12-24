#!/usr/bin/env python3
"""Automated QEMU smoke tests for UCS + Moonshine.

Phase 1: boot headless over serial, run shell commands, exercise the PMM,
         kernel heap, timer, and the ring-3/syscall demo, then exit QEMU via
         the isa-debug-exit device.
Phase 2: boot headless with an HMP monitor socket and a serial log file,
         inject "help<enter>" through the emulated PS/2 keyboard with
         sendkey, and verify the keyboard IRQ path works.
"""

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

QEMU = "qemu-system-x86_64"
DEBUG_EXIT = "isa-debug-exit,iobase=0xf4,iosize=0x04"


def normalize(data: bytes) -> str:
    return data.replace(b"\r\n", b"\n").replace(b"\r", b"\n").decode("utf-8", "replace")


def qemu_base(image: str) -> list[str]:
    return [
        QEMU,
        "-drive", f"format=raw,file={image}",
        "-m", "128M",
        "-no-reboot",
        "-display", "none",
    ]


def run_serial_phase(image: str, timeout: float = 25.0) -> tuple[bool, str]:
    # Terminal line-editing checks are interleaved with normal commands:
    #   - recall the previous command with the Up-arrow escape sequence
    #   - backspace an edited character
    #   - Ctrl+U kills the line, followed by a replacement command
    #   - history lists commands, clear emits ANSI erase + home
    commands = (
        "help\n"
        "info\n"
        "mem\n"
        "cpu\n"
        "map\n"
        "heaptest\n"
        "runuser\n"
        "sleep 30\n"
        "echo hello from UCS\n"
        "echo terminal-ok\n"
        "\x1b[A\n"                 # history up + enter -> terminal-ok again
        "echo abX\x7fc\n"          # backspace removes X -> "abc"
        "echo killme\x15echo survived\n"  # Ctrl+U then new command
        "history\n"
        "clear\n"                  # ANSI erase display + home to serial
        "echo after-clear\n"
        "quit\n"
    )

    proc = subprocess.Popen(
        qemu_base(image) + [
            "-device", DEBUG_EXIT,
            "-serial", "stdio",
            "-monitor", "none",
        ],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )

    time.sleep(1.2)  # let SeaBIOS + Moonshine + UCS reach the shell
    try:
        assert proc.stdin is not None
        proc.stdin.write(commands.encode())
        proc.stdin.flush()
    except (BrokenPipeError, AssertionError):
        pass

    # Keep stdin open until QEMU exits: closing the stdio chardev early can make
    # QEMU tear down before all buffered serial input has been consumed.
    timed_out = False
    try:
        proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        proc.kill()
        proc.wait()
    out = proc.stdout.read() if proc.stdout is not None else b""

    if timed_out:
        return False, "serial phase timed out\n" + normalize(out)

    log = normalize(out)
    failures = []
    required = [
        "Moonshine stage 2",
        "Kernel loaded, entering long mode",
        "Bootloader: Moonshine",
        "UCS shell ready.",
        "Physical memory manager:",
        "E820 memory map",
        "heaptest: after free used=0 bytes",
        "Hello from ring 3 (UCS user mode)!",
        "user: exit(42)",
        "runuser: returned 42",
        "sleeping 30 ms...",
        "awake",
        "hello from UCS",
        "terminal-ok",
        "\nabc\n",
        "\nsurvived\n",
        "echo terminal-ok",
        "\x1b[2J\x1b[H",
        "after-clear",
        "quit: requesting debug exit",
    ]
    for marker in required:
        if marker not in log:
            failures.append(f"missing output: {marker!r}")
    for bad in ("PANIC", "EXCEPTION", "unknown command", "invalid opcode"):
        if bad in log:
            failures.append(f"unexpected error output: {bad!r}")
    if "[A" in log:
        failures.append("escape sequence leaked as literal text: '[A'")
    if log.count("\nterminal-ok\n") < 2:
        failures.append("history recall did not re-run 'echo terminal-ok'")
    if proc.returncode != 1:
        failures.append(f"QEMU exit status {proc.returncode}, expected 1 (isa-debug-exit)")

    if failures:
        return False, "\n".join(failures) + "\n--- serial log ---\n" + log
    return True, log


def run_keyboard_phase(image: str) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="ucs-kbd-") as tmp:
        sock_path = os.path.join(tmp, "monitor.sock")
        serial_path = os.path.join(tmp, "serial.log")
        proc = subprocess.Popen(
            qemu_base(image) + [
                "-monitor", f"unix:{sock_path},server,nowait",
                "-serial", f"file:{serial_path}",
            ],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        try:
            for _ in range(100):
                if os.path.exists(sock_path):
                    break
                time.sleep(0.05)
            else:
                return False, "monitor socket did not appear"

            mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            mon.settimeout(2.0)
            mon.connect(sock_path)
            time.sleep(2.0)  # boot to the shell

            def send(command: str) -> None:
                mon.sendall((command + "\n").encode())
                time.sleep(0.18)

            for key in "help":
                send(f"sendkey {key}")
            send("sendkey ret")
            time.sleep(0.4)

            # Type "echo kbdtst" via the emulated PS/2 keyboard, press Enter.
            for key in "echo kbdtst":
                send(f"sendkey {'spc' if key == ' ' else key}")
            send("sendkey ret")
            time.sleep(0.3)
            # Up arrow (extended scancode E0 48) recalls the last command.
            send("sendkey up")
            send("sendkey ret")
            time.sleep(0.4)

            # Backspace editing: type "echo abx", backspace, "c" -> "abc".
            for key in "echo abx":
                send(f"sendkey {'spc' if key == ' ' else key}")
            send("sendkey backspace")
            send("sendkey c")
            send("sendkey ret")
            time.sleep(0.5)

            send("quit")
            mon.close()
        finally:
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)

        log = normalize(Path(serial_path).read_bytes()) if os.path.exists(serial_path) else ""
        failures = []
        if "UCS shell commands:" not in log:
            failures.append("keyboard-injected 'help' did not reach the shell")
        if log.count("\nkbdtst\n") < 2:
            failures.append("PS/2 Up-arrow history recall did not re-run 'echo kbdtst'")
        if "\nabc\n" not in log:
            failures.append("PS/2 Backspace editing did not produce 'abc'")
        if "PANIC" in log or "EXCEPTION" in log:
            failures.append("exception/panic during keyboard test")
        if "[A" in log:
            failures.append("PS/2 Up-arrow escape sequence leaked as literal text")
        if failures:
            return False, "\n".join(failures) + "\n--- serial log ---\n" + log
        return True, log


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", help="bootable disk image (build/ucs.img)")
    parser.add_argument("--show-log", action="store_true", help="print serial logs even on success")
    args = parser.parse_args()

    ok_serial, serial_log = run_serial_phase(args.image)
    print(f"[{'PASS' if ok_serial else 'FAIL'}] serial shell / memory / ring-3 test")
    if args.show_log or not ok_serial:
        print(serial_log)

    ok_keyboard, keyboard_log = run_keyboard_phase(args.image)
    print(f"[{'PASS' if ok_keyboard else 'FAIL'}] PS/2 keyboard IRQ test")
    if args.show_log or not ok_keyboard:
        print(keyboard_log)

    if ok_serial and ok_keyboard:
        print("All tests passed.")
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
