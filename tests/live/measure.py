#!/usr/bin/env python3
"""Measures how fast Omargo is and what it uses at rest, on the Hyprland it is
started in. It starts and quits Omargo itself, so quit yours first, and it opens
the panel a few times.

    tests/live/measure.py <omargo> [button]
    tests/live/measure.py <omargo> strip | settings | sidebar

With the name of a button in the window in front it also measures pressing it,
for which scripted_ai.py has to be the AI: then the time is Omargo's own, and not
that of a model. It takes about a minute, and half a minute more with a button.

With one of the three words it opens and closes only that, 100 times, and tells
what it does to the memory, which takes half a minute to a minute. The strip is
the small panel when that is what the settings say. The sidebar opens with its
button in the strip, which is pressed through the accessibility service and
python-gobject.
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
only = button if button in ("strip", "settings", "sidebar") else None
sockets = f"{os.environ['XDG_RUNTIME_DIR']}/hypr/{os.environ['HYPRLAND_INSTANCE_SIGNATURE']}/"


def run(*arguments):
    return subprocess.run([omargo, *arguments], capture_output=True, text=True).stdout


def hyprland(request, whole=False):
    with socket.socket(socket.AF_UNIX) as commands:
        commands.connect(sockets + ".socket.sock")
        commands.sendall(request.encode())
        said = commands.recv(65536)
        while whole and (more := commands.recv(65536)):
            said += more
        return said.decode()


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


def happens(*lines, limit=5):
    """The first of these events of Hyprland, without what it begins with."""
    global seen
    end = time.monotonic() + limit
    while True:
        while b"\n" in seen:
            line, seen = seen.split(b"\n", 1)
            for wanted in lines:
                if line.startswith(wanted):
                    return line[len(wanted):].decode()
        if not select.select([events], [], [], max(0, end - time.monotonic()))[0]:
            sys.exit(f"This didn't happen: {b' or '.join(lines).decode()}")
        seen += events.recv(65536)


def forget():
    """What happened before doesn't count."""
    global seen
    seen = b""
    while select.select([events], [], [], 0)[0]:
        events.recv(65536)


def places():
    return [(one["address"], one["at"], one["size"]) for one in json.loads(hyprland("j/clients", True))]


def settled(before, begun):
    """When the windows got their last place, or None when they stayed. What an app
    needs to draw itself at that size, and the animation there, are not in it."""
    last, moved = time.monotonic(), None
    while time.monotonic() - last < 0.15:
        if (now := places()) != before:
            before, last = now, time.monotonic()
            moved = (last - begun) * 1000
        time.sleep(0.002)
    return moved


def memory():
    text = open(f"/proc/{process.pid}/smaps_rollup").read()
    return sum(int(n) for n in re.findall(r"^Private_(?:Clean|Dirty):\s+(\d+)", text, re.M)) / 1024


def press(name):
    """A button of Omargo's own, by its name."""
    try:
        import gi
        gi.require_version("Atspi", "2.0")
        from gi.repository import Atspi
    except (ImportError, ValueError):
        sys.exit("This needs python-gobject and at-spi2-core.")
    desktop = Atspi.get_desktop(0)
    ways = [desktop.get_child_at_index(i) for i in range(desktop.get_child_count())]
    ways = [one for one in ways if one and one.get_process_id() == process.pid]
    while ways:
        one = ways.pop()
        if one.get_name() == name and one.get_role() == Atspi.Role.PUSH_BUTTON:
            one.do_action(0)
            return
        ways += [child for i in range(one.get_child_count()) if (child := one.get_child_at_index(i))]
    sys.exit(f"Omargo has no button “{name}” on the screen.")


def again_and_again(what, times=100):
    """Opens and closes it so many times. The first ones get everything there that
    stays; what grows without end shows in the second half."""
    opened, moved, had = [], [], []
    if what == "sidebar":
        run("toggle")
        happens(*layers)
    for i in range(times + 5):
        if i in (5, 5 + times // 2):
            had.append(memory())
        forget()
        before = places()
        begun = time.monotonic()
        if what == "strip":
            run("toggle")
            happens(*layers)
        else:
            run("settings") if what == "settings" else press("Show the steps in a window")
            window = happens(b"openwindow>>").split(",")[0]
        opened.append((time.monotonic() - begun) * 1000)
        if what == "strip" and (there := settled(before, begun)) is not None:
            moved.append(there)
        time.sleep(0.05)
        if what == "strip":
            run("toggle")
            happens(b"closelayer>>omargo-")
        else:
            hyprland(f'/dispatch hl.dsp.window.close({{ window = "address:0x{window}" }})')
            happens(b"closewindow>>" + window.encode())
        time.sleep(0.05)
    show(f"{what.capitalize()}, until it is on the screen", opened[5:])
    if len(moved) > 5:
        show("And until the windows have their places", moved[5:])
    time.sleep(3)
    print(f"{'Memory of its own':44} {had[0]:7.0f} MB before, {had[1]:.0f} MB halfway and {memory():.0f} MB after", flush=True)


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
events, seen = socket.socket(socket.AF_UNIX), b""
events.connect(sockets + ".socket2.sock")
layers = b"openlayer>>omargo-bar", b"openlayer>>omargo-panel"
starts = []
for _ in range(1 if only else 5):
    begun = time.monotonic()
    process = subprocess.Popen([omargo, "start", "--hidden"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               env=os.environ | ({"QT_LINUX_ACCESSIBILITY_ALWAYS_ON": "1"} if only == "sidebar" else {}))
    wait(lambda: state().get("running"))
    starts.append((time.monotonic() - begun) * 1000)
    time.sleep(1)
    if only:
        again_and_again(only)
        run("quit")
        sys.exit()
    if len(starts) < 5:
        run("quit")
        process.wait()
show("Start, until it answers", starts)

opened, moved = [], []
for _ in range(10):
    forget()
    before = places()
    begun = time.monotonic()
    hyprland('/dispatch hl.dsp.event("omargo:down")')
    happens(*layers)
    opened.append((time.monotonic() - begun) * 1000)
    hyprland('/dispatch hl.dsp.event("omargo:up")')
    # Only the strip takes a place of its own from them.
    if (there := settled(before, begun)) is not None:
        moved.append(there)
    time.sleep(0.15)
    run("toggle")
    time.sleep(0.3)
show("Shortcut, until the panel is on the screen", opened)
if moved:
    show("And until the windows have their places", moved)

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
print(f"{'Memory of its own':44} {memory():7.0f} MB")
print(f"{'The program itself':44} {os.path.getsize(omargo) / 1e6:7.1f} MB")
run("toggle")
rest(process.pid, "At rest, panel open")
run("quit")
