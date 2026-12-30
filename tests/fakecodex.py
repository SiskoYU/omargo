#!/usr/bin/env python3
# Stands in for Codex in codexengine_tests: speaks its protocol, keeps what it
# was sent in "log", and does what the first word of a request says. A file
# "mode" beside it makes it a Codex with something wrong.
import ctypes, json, os, signal, sys, threading, time

here = os.path.dirname(os.path.abspath(__file__))
mode = open(here + "/mode").read() if os.path.exists(here + "/mode") else ""
if mode == "launcher":
    sys.exit(127)
log = open(here + "/log", "a", buffering=1)
def note(entry):
    log.write(json.dumps(entry) + "\n")
death = ctypes.c_int()
ctypes.CDLL(None).prctl(2, ctypes.byref(death), 0, 0, 0)
note({"started": os.getpid(), "arguments": sys.argv[1:], "directory": os.getcwd(), "files": os.listdir("."),
      "deathSignal": death.value})
if mode == "broken":
    sys.exit(1)
if mode == "stubborn":
    signal.signal(signal.SIGTERM, signal.SIG_IGN)

def send(message):
    print(json.dumps(message), flush=True)
def event(method, **params):
    send({"method": method, "params": {"threadId": thread, "turnId": turn, **params}})
def ask(id, method, **params):
    send({"id": id, "method": method, "params": {"threadId": thread, "turnId": turn, **params}})
def say(text, pieces=2):
    item = {"type": "agentMessage", "id": "m", "text": ""}
    event("item/started", item=item)
    cut = len(text) // 2
    for piece in ([text[:cut], text[cut:]] if pieces else []):
        event("item/agentMessage/delta", itemId="m", delta=piece)
    event("item/completed", item={**item, "text": text})
def end(status="completed", error=None):
    global running
    running = False
    event("turn/completed", turn={"id": turn, "status": status, "items": [], "error": error})
def trouble(info, message="", details=None):
    return {"message": message, "codexErrorInfo": info, "additionalDetails": details}
def call(id, tool="act", **arguments):
    ask(id, "item/tool/call", callId="call-%d" % id, tool=tool, arguments=arguments)

# What a turn that was cut off still had to say, when the next one has begun.
def leftovers(old):
    global turn, running
    now, turn = turn, old
    say("Leftover.")
    call(90)
    event("error", error=retry, willRetry=True)
    end("interrupted")
    turn, running = now, True

threads = turns = asked = 0
thread = turn = left = ""
running = False
script = []
errors = {
    "limit": trouble("usageLimitExceeded", "You've hit your usage limit."),
    "many": trouble({"responseTooManyFailedAttempts": {"httpStatusCode": 429}}),
    "unauthorized": trouble({"httpConnectionFailed": {"httpStatusCode": 401}}),
    "model": trouble("other", "The 'x' model is not supported when using Codex with a ChatGPT account."),
    "nomodel": trouble("modelNotFound"),
    "busy": trouble("serverOverloaded"),
    "policy": trouble("cyberPolicy"),
    "long": trouble("contextWindowExceeded"),
    "sound": trouble("badRequest", "Invalid 'input': total audio is too long."),
    "cut": trouble("other", "stream disconnected before completion"),
    "strange": trouble("other", "secret-detail"),
}
retry = trouble({"responseStreamDisconnected": {"httpStatusCode": None}}, "Reconnecting... waiting for network")

def begin(words):
    global script
    word = words.split()[0]
    if word == "tool":
        call(1, say="Pressing Save", x=3)
        script = [lambda: (say("Saved."), end())]
    elif word == "two":
        say("Looking.")
        call(1, n=1)
        script = [lambda: call(2, n=2), lambda: (say("Done."), end())]
    elif word == "ponder":
        script = [lambda: (say("Noted."), end())]
        threading.Timer(0.4, call, [1]).start()
    elif word == "writes":
        threading.Timer(0.4, lambda: (event("item/started", item={"type": "agentMessage", "id": "m", "text": ""}), event("item/agentMessage/delta", itemId="m", delta="Done,"))).start()
    elif word == "foreign":
        ask(1, "item/commandExecution/requestApproval", command="rm -r x")
        script = [lambda: ask(2, "item/fileChange/requestApproval"), lambda: ask(3, "item/permissions/requestApproval"),
                  lambda: ask(4, "mcpServer/elicitation/request"), lambda: ask(5, "execCommandApproval"),
                  lambda: ask(6, "account/chatgptAuthTokens/refresh"), lambda: call(7, tool="shell", command="ls"),
                  lambda: (say("All refused."), end())]
    elif word == "alone":
        event("item/started", item={"type": "commandExecution", "id": "c", "command": "ls"})
    elif word == "crash":
        os._exit(1)
    elif word == "freeze":
        os.kill(os.getpid(), signal.SIGSTOP)
    elif word == "offline":
        event("error", error=retry, willRetry=True)
        time.sleep(6.2)
        event("error", error=retry, willRetry=True)
    elif word == "hiccup":
        event("error", error=retry, willRetry=True)
        say("Back again.")
        end()
    elif word == "used":
        event("account/rateLimits/updated", rateLimits={
            "primary": {"usedPercent": 40, "resetsAt": 1},
            "secondary": {"usedPercent": 100, "resetsAt": int(words.split()[1])}})
        end("failed", errors["limit"])
    elif word in errors:
        event("error", error=errors[word], willRetry=False)
        end("failed", errors[word])
    elif word == "whole":
        say("In one piece.", pieces=0)
        end()
    elif word not in ("slow", "deaf"):
        say("Hello there.")
        end()

for line in sys.stdin:
    message = json.loads(line)
    note(message)
    method, id, params = message.get("method"), message.get("id"), message.get("params", {})
    if method == "initialize":
        send({"id": id, "result": {}})
    elif method == "config/read":
        config = {"model_provider": "openai", "openai_base_url": None, "chatgpt_base_url": "https://chatgpt.com/backend-api/"}
        if mode in config:
            config[mode] = "https://gateway.example/v1"
        config.update((name, value.strip('"')) for name, value in (part.split("=", 1) for part in sys.argv if "_base_url=" in part))
        send({"id": id, "result": {"config": config}})
    elif method == "account/read":
        accounts = {"signedout": None, "key": {"type": "apiKey"}}
        account = accounts.get(mode.split(" ")[0], {"type": "chatgpt", "planType": "plus"})
        answer = {"id": id, "result": {"account": account, "requiresOpenaiAuth": True}}
        asked += 1
        if mode == "unknown" or (mode == "unknown once" and asked == 1):
            answer = {"id": id, "error": {"code": -32603, "message": "no account"}}
        if mode.endswith("late"):
            threading.Timer(0.5, send, [answer]).start()
        elif mode != "mute":
            send(answer)
    elif method == "model/list":
        def model(number, hidden, takes, note):
            return {"id": "id-%d" % number, "model": "fake-%d" % number, "displayName": "Fake %d" % number,
                    "hidden": hidden, "isDefault": number == 1, "inputModalities": takes, "description": note,
                    "serviceTiers": [{"id": "priority", "name": "Fast"}] if number == 1 else []}
        send({"id": id, "result": {"data": [model(1, False, ["text", "image", "audio"], "Quick."), model(2, False, ["text"], ""),
                                            model(3, True, ["text"], "")]}})
    elif method == "thread/loaded/list":
        send({"id": id, "result": {"data": [thread]}})
    elif method == "thread/start":
        threads += 1
        thread = "thread-%d" % threads
        send({"id": id, "result": {"thread": {"id": thread}, "isolatedDynamicTools": mode != "old"}})
    elif method == "turn/start":
        if running:
            note({"overlap": True})
        turns += 1
        turn, running = "turn-%d" % turns, True
        words = params["input"][0]["text"]
        if words.startswith("late"):
            time.sleep(0.3)
        if words.startswith("early"):
            event("turn/started", turn={"id": turn})
        send({"id": id, "result": {"turn": {"id": turn}}})
        event("turn/started", turn={"id": turn})
        if left:
            leftovers(left)
            left = ""
        if not words.startswith("late"):
            begin(words)
    elif method == "turn/steer":
        if params["input"][0]["text"] == "too late":
            say("Bye.")
            end()
            send({"id": id, "error": {"code": -32600, "message": "no active turn to steer"}})
        else:
            send({"id": id, "result": {"turnId": turn}})
            if words == "deaf":
                call(1)
            event("item/started", item={"type": "userMessage", "id": "u", "content": params["input"]})
            if words == "deaf":
                call(2)
                continue
            say("Noted.")
            end()
    elif method == "turn/interrupt" and mode == "not yet":
        mode = ""
        send({"id": id, "error": {"code": -32600, "message": "no active turn to interrupt"}})
    elif method == "turn/interrupt" and mode == "behind":
        script, running, left = [], False, turn
        send({"id": id, "error": {"code": -32600, "message": "no active turn to interrupt"}})
    elif method == "turn/interrupt" and words != "deaf":
        script = []
        send({"id": id, "result": {}})
        say("Leftover.")
        call(90)
        end("interrupted")
    elif method == "thread/unsubscribe":
        send({"id": id, "result": {"status": "unsubscribed"}})
    elif method is None and script and id != 90:
        script.pop(0)()
if mode == "stubborn":
    time.sleep(20)
