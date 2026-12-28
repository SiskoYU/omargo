#!/usr/bin/env python3
"""A pretend AI for trying Omargo by hand: an OpenAI-compatible server on this
PC that follows a few fixed rules instead of thinking, so a try costs nothing
and goes the same way every time.

    tests/live/scripted_ai.py [port]

Set it as "your own server" in Omargo: http://127.0.0.1:8765/v1

    search for <words>   fills in the first text field and presses Search
    use <name>           presses the control with that name; Omargo does "press"
                         by itself when it can
    where is <name>      draws a circle around it
    write a lot          types for a while, to try stopping it
    … and write <words>  types into the first text field
    open <anything>      opens the app named in $SCRIPTED_APP
"""

import json
import os
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

APP = os.environ.get("SCRIPTED_APP")
# Omargo leaves an old list out for a model on this PC.
LIST = re.compile("<screen>|The list of windows and controls that was here")
CONTROL = re.compile(r'^\[(\d+)\] ([a-z ]+?)(?: "([^"]*)")?(?: |$)', re.M)


def words_of(message):
    content = message.get("content") or ""
    if isinstance(content, str):
        return content
    return "\n".join(part.get("text", "") for part in content if part.get("type") == "text")


def control(screen, name=None, kind=None):
    for number, role, label in CONTROL.findall(screen):
        if (name and label.lower() == name.lower()) or (kind and kind in role):
            return int(number)
    return None


def reply(messages):
    """The next message: ("text", words) or ("tool", name, arguments)."""
    everything = [words_of(message) for message in messages]
    screen = next((text for text in reversed(everything) if "<screen>" in text), "")
    asked = max(i for i, message in enumerate(messages) if message["role"] == "user" and LIST.search(everything[i]) and "The screen now" not in everything[i])
    # A remark about the task before may come first, in brackets.
    request = next(line for line in everything[asked].split("\n") if line.strip() and not line.startswith("(")).strip()
    outcome = [text for message, text in zip(messages[asked + 1:], everything[asked + 1:]) if message["role"] == "tool"]
    if outcome and (match := re.match(r"where (?:is|do I|can I) (?:find )?(.+?)\??$", request, re.I)):
        return "text", "It's here. Click it, and tell me when you want me to do the rest."
    if outcome:
        return "text", "Done." if "not done" not in outcome[-1] else "That didn't work: " + outcome[-1].split("\n")[0]

    if match := re.match(r"search for (.+)", request, re.I):
        field, button = control(screen, kind="text"), control(screen, name="Search")
        if field and button:
            return "tool", "act", {"note": "Searching", "steps": [
                {"do": "click", "element": field, "target": "field"},
                {"do": "key", "keys": "Ctrl+A"},
                {"do": "type", "text": match[1]},
                {"do": "click", "element": button, "target": "Search"}]}
    if match := re.match(r"(?:press|use) (.+)", request, re.I):
        if button := control(screen, name=match[1]):
            return "tool", "act", {"steps": [{"do": "click", "element": button, "target": match[1]}]}
    if match := re.match(r"where (?:is|do I|can I) (?:find )?(.+?)\??$", request, re.I):
        named = next((label for _, _, label in CONTROL.findall(screen) if label and match[1].lower().startswith(label.lower())), match[1])
        if button := control(screen, name=named):
            return "tool", "mark", {"marks": [{"shape": "circle", "element": button, "label": f"{named} is here"}]}
    if match := re.match(r"(?:.+ and )?write (?!a lot)(.+)", request, re.I):
        if field := control(screen, kind="text"):
            return "tool", "act", {"steps": [{"do": "click", "element": field, "target": "field"}, {"do": "type", "text": match[1]}]}
    if re.match(r"(open|go to|no)\b", request, re.I) and APP:
        return "tool", "act", {"steps": [{"do": "open", "text": APP}]}
    if re.match(r"write a lot", request, re.I) and (field := control(screen, kind="text")):
        return "tool", "act", {"steps": [{"do": "click", "element": field, "target": "field"}, {"do": "type", "text": "omargo " * 600}]}
    return "text", f"I only know a few tricks, and “{request}” isn't one of them."


class Server(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        body = json.dumps({"object": "list", "data": [{"id": "scripted", "object": "model"}]}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        kind, *what = reply(request["messages"])
        print(time.strftime("%T"), kind, json.dumps(what, ensure_ascii=False)[:300], flush=True)
        if kind == "text":
            pieces = [{"content": word + " "} for word in what[0].split()]
        else:
            call = {"index": 0, "id": f"call_{time.time_ns()}", "type": "function", "function": {"name": what[0], "arguments": json.dumps(what[1])}}
            pieces = [{"tool_calls": [call]}]
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        for piece in pieces + [{}]:
            reason = None if piece else ("stop" if kind == "text" else "tool_calls")
            chunk = {"object": "chat.completion.chunk", "model": "scripted", "choices": [{"index": 0, "delta": piece, "finish_reason": reason}]}
            self.wfile.write(f"data: {json.dumps(chunk)}\n\n".encode())
        self.wfile.write(b"data: [DONE]\n\n")
        self.close_connection = True


ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 8765), Server).serve_forever()
