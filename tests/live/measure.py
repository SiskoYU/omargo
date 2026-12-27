#!/usr/bin/env python3
"""Measures how fast Omargo is and what it uses at rest, on the Hyprland it is
started in. It starts and quits Omargo itself, so quit yours first, and it opens
the panel a few times.

    tests/live/measure.py <omargo> [button]

With the name of a button in the window in front it also measures pressing it,
for which scripted_ai.py has to be the AI: then the time is Omargo's own, and not
that of a model. It takes about a minute.
"""

import json
import os
import re
import select
import socket
import statistics
import subprocess
import sys
import time

omargo, button = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None
sockets = f"{os.environ['XDG_RUNTIME_DIR']}/hypr/{os.environ['HYPRLAND_INSTANCE_SIGNATURE']}/"


def run(*arguments):
    return subprocess.run([omargo, *arguments], capture_output=True, text=True).stdout


def hyprland(request):
    with socket.socket(socket.AF_UNIX) as commands:
        commands.connect(sockets + ".socket.sock")
        commands.sendall(request.encode())
        return commands.recv(65536).decode()


def state():
    return json.loads(run("status", "--json") or "{}")


def wait(ready, limit=10):
    end = time.monotonic() + limit
    while time.monotonic() < end:
        if ready():
            return
        time.sleep(0.002)
    sys.exit("That took too long.")


def show(what, values, unit="ms"):
    values = sorted(values)
    print(f"{what:44} {statistics.median(values):7.0f} {unit}   ({values[0]:.0f} to {values[-1]:.0f}, {len(values)} times)", flush=True)


def task(request, times):
    took = []
    for _ in range(times):
        begun = time.monotonic()
        run("ask", request)
        wait(lambda: state().get("state") in ("done", "hidden", "problem", "confirming"))
        took.append((time.monotonic() - begun) * 1000)
        if (now := state()["state"]) in ("problem", "confirming"):
            sys.exit(f"“{request}” ended in {now}.")
        time.sleep(0.4)
    return took


def used(pid):
    """Processor time in ms, and how often each of its threads woke up."""
    fields = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    wakes = {}
    for thread in os.listdir(f"/proc/{pid}/task"):
        wakes[thread] = int(re.search(r"^voluntary_ctxt_switches:\s+(\d+)", open(f"/proc/{pid}/task/{thread}/status").read(), re.M)[1])
    return (int(fields[11]) + int(fields[12])) * 1000 / os.sysconf("SC_CLK_TCK"), wakes


def rest(pid, what, seconds=15):
    # What came before has to run out first.
    time.sleep(6)
    before = used(pid)
    time.sleep(seconds)
    after = used(pid)
    woke = sum(count - before[1].get(thread, 0) for thread, count in after[1].items())
    print(f"{what:44} {after[0] - before[0]:7.0f} ms of processor time and {woke} wake-ups in {seconds} s", flush=True)


if state().get("running"):
    sys.exit("Omargo is running already. Quit it first.")
starts = []
for _ in range(5):
    begun = time.monotonic()
    process = subprocess.Popen([omargo, "start", "--hidden"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait(lambda: state().get("running"))
    starts.append((time.monotonic() - begun) * 1000)
    time.sleep(1)
    if len(starts) < 5:
        run("quit")
        process.wait()
show("Start, until it answers", starts)

events = socket.socket(socket.AF_UNIX)
events.connect(sockets + ".socket2.sock")
opened = []
for _ in range(10):
    while select.select([events], [], [], 0)[0]:
        events.recv(65536)
    begun = time.monotonic()
    hyprland('/dispatch hl.dsp.event("omargo:down")')
    seen = b""
    while b"openlayer>>omargo-panel" not in seen:
        if not select.select([events], [], [], 5)[0]:
            sys.exit("The panel didn't open.")
        seen += events.recv(65536)
    opened.append((time.monotonic() - begun) * 1000)
    hyprland('/dispatch hl.dsp.event("omargo:up")')
    time.sleep(0.3)
    run("toggle")
    time.sleep(0.3)
show("Shortcut, until the panel is on the screen", opened)

show("“go to workspace 1”, no AI", task("go to workspace 1", 10))
if button:
    show("A question, answered by the AI", task("hello", 10))
    show(f"“where is {button}”, circle drawn", task(f"where is {button}", 10))
    show(f"“use {button}”, mouse and all", task(f"use {button}", 10))
    show(f"“press {button}”, the same without AI", task(f"press {button}", 10))
    run("toggle")
if state()["state"] != "hidden":
    run("toggle")
if state()["state"] != "hidden":
    run("toggle")
rest(process.pid, "At rest, panel closed")
memory = open(f"/proc/{process.pid}/smaps_rollup").read()
print(f"{'Memory of its own':44} {sum(int(n) for n in re.findall(r'^Private_(?:Clean|Dirty):\s+(\d+)', memory, re.M)) / 1024:7.0f} MB")
print(f"{'The program itself':44} {os.path.getsize(omargo) / 1e6:7.1f} MB")
run("toggle")
rest(process.pid, "At rest, panel open")
run("quit")
