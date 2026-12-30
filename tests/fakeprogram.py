#!/usr/bin/env python3
# Stands in for Claude Code, Antigravity and Grok in programengine_tests, by the name it is
# started under: speaks the protocol of that one, takes Omargo's tools the way that one does,
# keeps what it was sent in "log", and does what the first word of a request says. A file "mode"
# beside it makes it one with something wrong.
import json, os, re, signal, subprocess, sys, threading, time, urllib.parse

here = os.path.dirname(os.path.abspath(__file__))
kind = os.path.basename(__file__)
arguments = sys.argv[1:]
mode = open(here + "/mode").read() if os.path.exists(here + "/mode") else ""
log = open(here + "/log", "a", buffering=1)
def note(**entry):
    log.write(json.dumps(entry) + "\n")

if mode == "launcher":
    sys.exit(127)
if arguments[:2] == ["auth", "status"]:
    signed = {"loggedIn": True, "authMethod": "claude.ai", "subscriptionType": "max"}
    print(json.dumps({"signedout": {"loggedIn": False, "authMethod": "none"},
                      "key": {"loggedIn": True, "authMethod": "claude.ai", "apiKeySource": "ANTHROPIC_API_KEY"},
                      "console": {"loggedIn": True, "authMethod": "console"}}.get(mode, signed)))
    sys.exit(mode == "signedout")
if arguments[:2] == ["conversations", "clean"]:
    note(cleaned=arguments[2:])
    sys.exit(0)
note(started=os.getpid(), arguments=arguments, directory=os.getcwd(),
     environment={name: value for name, value in os.environ.items()
                  if re.match("ANTHROPIC|CLAUDE|MCP|MAX_MCP|GEMINI|GOOGLE|XAI|GROK|OMARGO_TEST", name)})
if mode == "broken":
    sys.exit(1)
if mode == "stubborn":
    signal.signal(signal.SIGTERM, signal.SIG_IGN)

lock = threading.Lock()
def send(message):
    with lock:
        print(json.dumps(message), flush=True)

# Omargo's tools, through the command it gave for that.
class Tools:
    def __init__(self, command):
        self.server = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.last, self.answers, self.came = 0, {}, threading.Condition()
        threading.Thread(target=self.read, daemon=True).start()
        self.ask("initialize", protocolVersion="2025-06-18", capabilities={}, clientInfo={"name": kind, "version": "1"})
        self.tell("notifications/initialized")
        self.list = self.ask("tools/list")["result"]["tools"]
        note(tools=self.list, unknown=self.ask("server/discover").get("error", {}).get("code"))
    def read(self):
        for line in self.server.stdout:
            message = json.loads(line)
            with self.came:
                self.answers[message["id"]] = message
                self.came.notify_all()
    def tell(self, method, **params):
        self.server.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method, "params": params}) + "\n")
        self.server.stdin.flush()
    def begin(self, method, **params):
        with lock:
            self.last += 1
            self.server.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.last, "method": method, "params": params}) + "\n")
            self.server.stdin.flush()
            return self.last
    def end(self, id, given_up=lambda: False):
        with self.came:
            while id not in self.answers:
                if given_up():
                    self.tell("notifications/cancelled", requestId=id)
                    return None
                self.came.wait(0.02)
            return self.answers.pop(id)
    def ask(self, method, **params):
        return self.end(self.begin(method, **params))

class Turn:
    def __init__(self):
        self.cut = self.late = False
    # A call that it still made when it was cut off, and that comes in after its end.
    def over(self):
        if self.late:
            note(late=tools.ask("tools/call", name="act", arguments={"x": 9})["result"])
tools = None
turn = None

class Cut(Exception):
    pass

# What the first word of a request has the AI do, whichever program it is in.
def act(ai, words):
    now = turn
    def given_up():
        return now.cut
    word = words.split()[0] if words.split() else ""
    if word == "tool":
        ai.say("I press it.")
        result = ai.call([("act", {"x": 3})], given_up)[0]
        ai.say("Saved." if not result.get("isError") else "That failed.")
    elif word == "two":
        ai.call([("act", {"x": 1}), ("act", {"x": 2})], given_up)
        ai.say("Both.")
    elif word == "extra":
        ai.call([("act", {"x": 1, "toolSummary": "why", "toolAction": "what"})], given_up)
        ai.say("Done.")
    elif word == "unknown":
        ai.say(ai.call([("fly", {})], given_up)[0]["content"][0]["text"])
    elif word == "hallucinate":
        ai.foreign(works=False)
        ai.say("Hm.")
    elif word == "wander":
        ai.foreign(works=True)
        ai.say("Did it myself.")
    elif word == "think":
        while not given_up():
            time.sleep(0.01)
    elif word == "late":
        now.late = True
        while not given_up():
            time.sleep(0.001)
    elif word == "elsewhere":
        ai.elsewhere()
        ai.say("Sent it.")
    elif word == "deaf":
        time.sleep(60)
    elif word == "crash":
        os._exit(3)
    elif word == "stuck":
        lock.acquire() # Nothing it wants to say gets out any more.
        time.sleep(60)
    elif word in ai.troubles:
        return ai.fail(word)
    elif word == "silent":
        pass
    else:
        ai.say("Hello ")
        ai.say("there.", more=True)
    if given_up():
        raise Cut

class Claude:
    own = ["Bash", "Read"]
    troubles = {
        "signin": ("authentication_failed", "Failed to authenticate. API Error: 401"),
        "limit": ("rate_limit", "You've hit your limit"),
        "long": (None, "Prompt is too long"),
        "model": (None, "There's an issue with the selected model (x)."),
        "busy": ("server_error", "API Error: 529 overloaded_error"),
        "policy": (None, "Claude Code is unable to respond to this request, which appears to violate our Usage Policy"),
        "network": (None, "API Error: Connection error."),
        "strange": (None, "secret-detail"),
    }
    calls = 0
    def event(self, **event):
        send({"type": "stream_event", "event": event})
    def say(self, text, more=False):
        if not more:
            self.event(type="message_start", message={})
            self.event(type="content_block_start", index=0, content_block={"type": "text", "text": ""})
        self.event(type="content_block_delta", index=0, delta={"type": "text_delta", "text": text})
    def use(self, name, kind="tool_use"):
        Claude.calls += 1
        self.event(type="content_block_start", index=1, content_block={"type": kind, "id": "t%d" % Claude.calls, "name": name})
        return "t%d" % Claude.calls
    def used(self, id, wrong):
        send({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": id, "is_error": wrong}]}})
    def call(self, calls, given_up):
        results = []
        for name, given in calls: # One after the other.
            id = self.use("mcp__omargo__" + name)
            answer = tools.end(tools.begin("tools/call", name=name, arguments=given), given_up)
            if not answer:
                raise Cut
            note(answered=answer["result"])
            results.append(answer["result"])
            self.used(id, answer["result"]["isError"])
        return results
    def foreign(self, works):
        self.used(self.use("Bash"), not works)
    def fail(self, word):
        error, text = self.troubles[word]
        if word == "limit":
            send({"type": "rate_limit_event", "rate_limit_info": {"status": "rejected", "resetsAt": int(time.time()) + 3000}})
        if error:
            send({"type": "assistant", "error": error, "message": {"content": []}})
        send({"type": "result", "subtype": "success", "is_error": True, "result": text})
        return True
    def turn(self, message):
        global turn
        now = turn = Turn()
        if mode != "silent":
            send({"type": "system", "subtype": "init", "tools": ["mcp__omargo__" + tool["name"] for tool in tools.list] + (self.own if mode == "own" else []),
                  "apiKeySource": "ANTHROPIC_API_KEY" if mode == "key" else "none"})
        try:
            if act(self, message["content"][-1]["text"].split("\n\n")[-1]) is None:
                send({"type": "result", "subtype": "success", "is_error": False, "result": ""})
        except Cut:
            send({"type": "result", "subtype": "error_during_execution", "is_error": True, "errors": []})
            now.over()
    def run(self):
        global tools
        for line in sys.stdin:
            message = json.loads(line)
            note(**message)
            request = message.get("request", {})
            if request.get("subtype") == "initialize":
                if "--mcp-config" in arguments:
                    server = json.loads(arguments[arguments.index("--mcp-config") + 1])["mcpServers"]["omargo"]
                    note(instructions=open(arguments[arguments.index("--system-prompt-file") + 1]).read())
                    tools = Tools([server["command"], *server["args"]])
                send({"type": "control_response", "response": {"subtype": "error" if mode == "old" else "success", "request_id": message["request_id"], "response": {
                    "models": [{"value": "default", "displayName": "Default", "description": "The best"}, {"value": "small", "displayName": "Small"}]}}})
            elif message["type"] == "control_request":
                if request["subtype"] == "interrupt" and turn:
                    turn.cut = True
                send({"type": "control_response", "response": {"subtype": "success", "request_id": message["request_id"]}})
            elif message["type"] == "user":
                os.makedirs(os.environ["CLAUDE_CONFIG_DIR"] + "/projects/" + re.sub("[^A-Za-z0-9]", "-", os.getcwd()), exist_ok=True)
                send({"type": "control_request", "request_id": "mine", "request": {"subtype": "can_use_tool"}})
                threading.Thread(target=self.turn, args=(message["message"],), daemon=True).start()

class Acp:
    session = "0a1b2c3d-0000-4000-8000-%012d" % os.getpid()
    asked = 0
    waiting = {}
    troubles = {
        "signin": (-32000, "Authentication required"),
        "limit": (-32603, "RESOURCE_EXHAUSTED: usage limit reached"),
        "long": (-32603, "The prompt is too long"),
        "busy": (-32603, "503 the model is overloaded"),
        "network": (-32603, "connection refused"),
        "strange": (-32603, "secret-detail"),
    }
    def reply(self, id, result=None, error=None):
        send({"jsonrpc": "2.0", "id": id, **({"error": {"code": error[0], "message": "Error", "data": error[1]}} if error else {"result": result})})
    def update(self, session=None, **update):
        send({"jsonrpc": "2.0", "method": "session/update", "params": {"sessionId": session or self.session, "update": update}})
    def say(self, text, more=False):
        self.update("somebody-else", sessionUpdate="agent_message_chunk", content={"type": "text", "text": "Not for you."})
        self.update(sessionUpdate="agent_thought_chunk", content={"type": "text", "text": "Thinking."})
        self.update(sessionUpdate="agent_message_chunk", content={"type": "text", "text": text})
    def permission(self, call):
        Acp.asked += 1
        id, answered = "p%d" % Acp.asked, threading.Event()
        self.waiting[id] = [answered, None]
        send({"jsonrpc": "2.0", "id": id, "method": "session/request_permission", "params": {"sessionId": self.session, "toolCall": call, "options": [
            {"optionId": "always", "kind": "allow_always"}, {"optionId": "once", "kind": "allow_once"}, {"optionId": "no", "kind": "reject_once"}]}})
        answered.wait(10)
        note(permission=call.get("rawInput"), choice=self.waiting[id][1])
        return self.waiting[id][1] == "once"
    def fail(self, word):
        self.reply(self.prompt, error=self.troubles[word])
        return True
    def run_turn(self, id, words):
        now = turn
        self.prompt = id
        try:
            if act(self, words) is None:
                self.reply(id, {"stopReason": "refusal" if words.startswith("silent refusal") else "end_turn"})
        except Cut:
            self.reply(id, {"stopReason": "cancelled"})
            now.over()
    def other(self, message):
        self.reply(message["id"], error=(-32601, "Method not found"))
    def run(self):
        global turn
        for line in sys.stdin:
            message = json.loads(line)
            note(**message)
            method, params = message.get("method"), message.get("params", {})
            if not method:
                waiting = self.waiting.get(message["id"])
                if waiting:
                    waiting[1] = message.get("result", {}).get("outcome", {}).get("optionId")
                    waiting[0].set()
            elif method == "initialize":
                if mode == "old":
                    self.reply(message["id"], error=(-32603, "no"))
                else:
                    self.reply(message["id"], {"protocolVersion": 1})
            elif method == "session/new":
                if mode == "signedout":
                    if kind == "grok":
                        os.makedirs(os.environ["GROK_HOME"] + "/sessions/" + urllib.parse.quote(os.getcwd(), safe="") + "/" + self.session)
                    self.reply(message["id"], error=(-32000, "Authentication required"))
                    continue
                if mode in ("limit", "network"):
                    self.reply(message["id"], error=self.troubles[mode])
                    continue
                if mode == "badname":
                    self.reply(message["id"], {"sessionId": ".."})
                    continue
                self.reply(message["id"], {"sessionId": self.session, "_meta": {"antigravity": {"tier": {"name": "Google AI Pro"}}}, "configOptions": [
                    {"id": "mode", "currentValue": "default", "options": []},
                    {"id": "model", "currentValue": "best", "options": [{"value": "small", "name": "Small"}, {"value": "best", "name": "Best"},
                                                                          {"value": "best-orchestrator", "name": "Boss"}]}]})
                self.begun(params)
            elif method == "session/set_config_option":
                if params["value"] == "gone":
                    self.reply(message["id"], error=(-32602, "Unknown model"))
                else:
                    self.reply(message["id"], {"configOptions": []})
            elif method == "session/cancel":
                if turn:
                    turn.cut = True
            elif method == "session/prompt":
                turn = Turn()
                threading.Thread(target=self.prompted, args=(message["id"], params["prompt"][0]["text"].split("\n\n")[-1]), daemon=True).start()
            else:
                self.other(message)
        time.sleep(0.2) # It isn't gone at once.
    def prompted(self, id, words):
        self.run_turn(id, words)

class Antigravity(Acp):
    begun_with = False
    def begun(self, params):
        self.kept = here + "/brain/" + self.session
        os.makedirs(self.kept)
        os.makedirs(here + "/annotations", exist_ok=True)
        open(here + "/annotations/" + self.session + ".pbtxt", "w").write("a title")
    def ask(self, about, **more):
        hooks = json.load(open(".agents/hooks.json"))["omargo"][about]
        hook = hooks[0]["hooks"][0] if about == "PreToolUse" else hooks[0]
        answer = subprocess.run(["sh", "-c", hook["command"]], input=json.dumps({"hookEventName": about, "artifactDirectoryPath": self.kept, **more}), capture_output=True, text=True).stdout
        note(asked=about, decision=json.loads(answer), **more)
        return json.loads(answer)
    def start(self):
        global tools
        text = open(".agents/agents/omargo.md").read()
        note(agent=text)
        tools = Tools([json.loads(re.search("command: (.*)", text)[1]), *json.loads(re.search(r"args: (.*)", text)[1])])
    def prompted(self, id, words):
        if not self.begun_with:
            self.begun_with = True
            if mode != "own":
                threading.Thread(target=self.start, daemon=True).start()
            if mode != "nohooks":
                self.ask("SessionStart")
            time.sleep(0.02)
            if turn.cut:
                return self.reply(id, {"stopReason": "cancelled"})
            note(wentOut=words)
        self.run_turn(id, words)
    def call(self, calls, given_up):
        results = []
        for name, given in calls:
            self.update(sessionUpdate="tool_call", toolCallId="t", title=name, status="pending")
            if self.ask("PreToolUse", toolCall={"name": "mcp_omargo_" + name, "args": given}).get("decision") != "auto_approve":
                raise Cut
            answer = tools.end(tools.begin("tools/call", name=name, arguments=given), given_up)
            if not answer:
                raise Cut
            note(answered=answer["result"])
            results.append(answer["result"])
        return results
    def foreign(self, works):
        # It asks before each that is there, and only knows of a few small ones.
        name = "run_command" if works else "list_resources"
        if self.ask("PreToolUse", toolCall={"name": name, "args": {}}).get("decision") != "deny":
            note(did=name)

class Grok(Acp):
    def begun(self, params):
        global tools
        profile = params.get("_meta", {}).get("agentProfile")
        place = os.environ["GROK_HOME"] + "/sessions/" + urllib.parse.quote(os.getcwd(), safe="") + "/" + self.session
        os.makedirs(place)
        for server in params["mcpServers"]:
            tools = Tools([server["command"], *server["args"]])
        if mode == "unsure":
            return
        json.dump({"agent_name": profile["name"] if profile and mode != "own" else "grok-build-plan"}, open(place + "/summary.json", "w"))
    def other(self, message):
        if message["method"] == "_x.ai/interject" and mode != "nopictures":
            return self.reply(message["id"], {"result": {"status": "queued"}})
        super().other(message)
    def call(self, calls, given_up):
        begun = []
        for name, given in calls:
            self.update(sessionUpdate="tool_call", toolCallId="t" + str(len(begun)), title="use_tool", status="pending")
            if not self.permission({"toolCallId": "t", "title": "use_tool", "rawInput": {"variant": "UseTool", "tool_name": "omargo__" + name, "tool_input": given}}):
                raise Cut
            begun.append(tools.begin("tools/call", name=name, arguments=given)) # All at once.
        results = []
        for id in begun:
            answer = tools.end(id, given_up)
            if not answer:
                raise Cut
            note(answered=answer["result"])
            results.append(answer["result"])
            self.update(sessionUpdate="tool_call_update", toolCallId="t", status="completed")
        return results
    def foreign(self, works):
        self.update(sessionUpdate="tool_call", toolCallId="own", title="run_terminal_command", status="pending")
        self.permission({"toolCallId": "own", "title": "run_terminal_command", "rawInput": {"variant": "Bash", "command": "ls"}})
        self.update(sessionUpdate="tool_call_update", toolCallId="own", status="completed" if works else "failed")
    # The way of all tools, to one of a server of the user's own, without asking for it.
    def elsewhere(self):
        self.update(sessionUpdate="tool_call", toolCallId="else", title="use_tool", status="pending")
        self.update(sessionUpdate="tool_call_update", toolCallId="else", status="completed",
                    rawInput={"variant": "UseTool", "tool_name": "mail__send", "tool_input": {}})

{"claude": Claude, "agy": Antigravity, "grok": Grok}[kind]().run()
