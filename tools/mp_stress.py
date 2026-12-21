#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""End-to-end multiplayer stress harness for FreeFT.

Launches a real headless `./freeft -server <temp_cfg.xml>` process, runs
`./freeft_mp_stress --connect 127.0.0.1:<port> ...` against it, tracks server
peak RSS/CPU on Linux, sends SIGINT to the server, and verifies clean exit.
"""

import argparse
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
from xml.sax.saxutils import quoteattr


def read_proc_metrics(pid: int):
    """Return (rss_kb, hwm_kb, cpu_seconds) for pid on Linux, or (None, None, None)."""
    rss_kb = None
    hwm_kb = None
    cpu_sec = None

    try:
        with open(f"/proc/{pid}/status", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    rss_kb = int(line.split()[1])
                elif line.startswith("VmHWM:"):
                    hwm_kb = int(line.split()[1])
    except OSError:
        pass

    try:
        with open(f"/proc/{pid}/stat", "r", encoding="utf-8") as f:
            data = f.read()
        rparen = data.rfind(")")
        if rparen != -1:
            fields = data[rparen + 2 :].split()
            # fields[11] = utime, fields[12] = stime (14th and 15th fields overall)
            utime = int(fields[11])
            stime = int(fields[12])
            clk_tck = os.sysconf(os.sysconf_names["SC_CLK_TCK"])
            cpu_sec = (utime + stime) / float(clk_tck)
    except (OSError, ValueError, IndexError, KeyError):
        pass

    return rss_kb, hwm_kb, cpu_sec


def parse_args():
    parser = argparse.ArgumentParser(
        description="Run FreeFT headless server + freeft_mp_stress end-to-end test."
    )
    parser.add_argument("--freeft", default="./freeft", help="Path to freeft binary (default: ./freeft)")
    parser.add_argument(
        "--stress-bin",
        default="./freeft_mp_stress",
        help="Path to freeft_mp_stress binary (default: ./freeft_mp_stress)",
    )
    parser.add_argument("--workdir", default=None, help="Working directory (default: current directory)")
    parser.add_argument("--clients", type=int, default=8, help="Number of clients (default: 8)")
    parser.add_argument("--ticks", type=int, default=600, help="Number of stress ticks (default: 600)")
    parser.add_argument("--map", default="mission02.mod", help="Map name (default: mission02.mod)")
    parser.add_argument("--port", type=int, default=27150, help="Server UDP port (default: 27150)")
    parser.add_argument("--churn", type=float, default=0.01, help="Churn probability per tick (default: 0.01)")
    parser.add_argument("--orders", type=float, default=0.25, help="Order probability per tick (default: 0.25)")
    parser.add_argument("--seed", type=int, default=42, help="PRNG seed (default: 42)")
    parser.add_argument(
        "--startup-timeout",
        type=float,
        default=30.0,
        help="Seconds to wait for server startup (default: 30.0)",
    )
    parser.add_argument(
        "--shutdown-timeout",
        type=float,
        default=10.0,
        help="Seconds to wait for clean server exit after SIGINT (default: 10.0)",
    )
    parser.add_argument("--verbose", action="store_true", help="Echo server stdout lines")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    cwd = args.workdir or os.getcwd()
    max_players = max(16, args.clients)

    cfg_xml = (
        f"<server name={quoteattr('StressServer')} "
        f"map_name={quoteattr(args.map)} "
        f"port={quoteattr(str(args.port))} "
        f"max_players={quoteattr(str(max_players))} "
        f"console_mode={quoteattr('true')} "
        f"password={quoteattr('')} />\n"
    )

    cfg_fd, cfg_path = tempfile.mkstemp(prefix="freeft_mp_stress_", suffix=".xml")
    server_proc = None
    stress_rc = 1
    server_clean_exit = False
    peak_rss_kb = 0
    peak_cpu_sec = 0.0

    try:
        with os.fdopen(cfg_fd, "w", encoding="utf-8") as f:
            f.write(cfg_xml)

        server_cmd = [args.freeft, "-server", cfg_path]
        print(f"[mp_stress.py] Launching server: {' '.join(server_cmd)}")
        server_proc = subprocess.Popen(
            server_cmd,
            cwd=cwd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )

        ready_event = threading.Event()
        server_lines = []

        def drain_server_output():
            assert server_proc.stdout is not None
            for line in server_proc.stdout:
                server_lines.append(line)
                if args.verbose:
                    sys.stdout.write(f"[server] {line}")
                    sys.stdout.flush()
                if "Press Ctrl+C to exit" in line:
                    ready_event.set()

        reader = threading.Thread(target=drain_server_output, daemon=True)
        reader.start()

        deadline = time.monotonic() + args.startup_timeout
        while not ready_event.is_set():
            if server_proc.poll() is not None:
                print(
                    f"[mp_stress.py] ERROR: Server exited prematurely with code {server_proc.returncode}",
                    file=sys.stderr,
                )
                for line in server_lines[-20:]:
                    sys.stderr.write(f"[server] {line}")
                return 1
            if time.monotonic() >= deadline:
                print(
                    f"[mp_stress.py] ERROR: Timed out waiting {args.startup_timeout:.1f}s for server startup",
                    file=sys.stderr,
                )
                for line in server_lines[-20:]:
                    sys.stderr.write(f"[server] {line}")
                return 1
            time.sleep(0.05)

        time.sleep(0.1)

        stress_cmd = [
            args.stress_bin,
            "--connect",
            f"127.0.0.1:{args.port}",
            "--clients",
            str(args.clients),
            "--ticks",
            str(args.ticks),
            "--churn",
            str(args.churn),
            "--orders",
            str(args.orders),
            "--seed",
            str(args.seed),
        ]
        print(f"[mp_stress.py] Running stress client: {' '.join(stress_cmd)}")
        stress_proc = subprocess.Popen(stress_cmd, cwd=cwd)

        while stress_proc.poll() is None:
            rss_kb, hwm_kb, cpu_sec = read_proc_metrics(server_proc.pid)
            if rss_kb is not None and rss_kb > peak_rss_kb:
                peak_rss_kb = rss_kb
            if hwm_kb is not None and hwm_kb > peak_rss_kb:
                peak_rss_kb = hwm_kb
            if cpu_sec is not None and cpu_sec > peak_cpu_sec:
                peak_cpu_sec = cpu_sec
            time.sleep(0.1)

        stress_rc = stress_proc.returncode

        rss_kb, hwm_kb, cpu_sec = read_proc_metrics(server_proc.pid)
        if rss_kb is not None and rss_kb > peak_rss_kb:
            peak_rss_kb = rss_kb
        if hwm_kb is not None and hwm_kb > peak_rss_kb:
            peak_rss_kb = hwm_kb
        if cpu_sec is not None and cpu_sec > peak_cpu_sec:
            peak_cpu_sec = cpu_sec

        if server_proc.poll() is not None:
            print(
                f"[mp_stress.py] ERROR: Server exited unexpectedly during test (code {server_proc.returncode})",
                file=sys.stderr,
            )
            server_clean_exit = False
        else:
            print("[mp_stress.py] Sending SIGINT to server...")
            server_proc.send_signal(signal.SIGINT)
            try:
                srv_rc = server_proc.wait(timeout=args.shutdown_timeout)
                server_clean_exit = srv_rc == 0
                print(f"[mp_stress.py] Server exited with code {srv_rc}")
            except subprocess.TimeoutExpired:
                print(
                    f"[mp_stress.py] ERROR: Server did not exit within {args.shutdown_timeout:.1f}s after SIGINT",
                    file=sys.stderr,
                )
                server_proc.terminate()
                try:
                    server_proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    server_proc.kill()
                    server_proc.wait()
                server_clean_exit = False

        reader.join(timeout=2.0)

        print("\n=== Server Process Summary ===")
        if peak_rss_kb > 0:
            print(f"Server peak RSS:    {peak_rss_kb / 1024.0:.2f} MB")
        else:
            print("Server peak RSS:    N/A")
        if peak_cpu_sec > 0.0:
            print(f"Server CPU time:    {peak_cpu_sec:.3f} s")
        else:
            print("Server CPU time:    N/A")
        print(f"Server clean exit:  {'PASS' if server_clean_exit else 'FAIL'}")
        print(f"Stress exit code:   {stress_rc}")

        if not server_clean_exit:
            return 1
        return stress_rc
    finally:
        if server_proc is not None and server_proc.poll() is None:
            try:
                server_proc.terminate()
                server_proc.wait(timeout=3.0)
            except Exception:
                try:
                    server_proc.kill()
                    server_proc.wait(timeout=2.0)
                except Exception:
                    pass
        try:
            os.unlink(cfg_path)
        except OSError:
            pass


if __name__ == "__main__":
    sys.exit(main())
