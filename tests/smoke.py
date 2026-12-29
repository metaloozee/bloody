from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shlex
import math
import shutil
from datetime import datetime
from zoneinfo import ZoneInfo
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import uuid


DAEMON = Path(__file__).resolve().parent.parent / "build/bloodyd"
MODELS = ["test", "test-alt"]
ACCOUNT = "test@example.org"
SCHEMA_VERSION = 2


class Client:
    def __init__(self, connection):
        self.connection = connection
        self.buffer = b""
        self.last = {}
        self.opened = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.connection.close()

    def command(self, op, text="", **fields):
        data = json.dumps(dict(op=op, text=text, **fields))
        self.connection.sendall((data + "\n").encode())

    def wait(self, label, predicate, timeout=5):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            line, sep, rest = self.buffer.partition(b"\n")
            if sep:
                self.buffer = rest
                message = json.loads(line)
                if "threads" not in message:
                    self.opened = message
                    continue
                self.last = message
                if predicate(self.last):
                    return self.last
                continue
            self.connection.settimeout(max(0.001, deadline - time.monotonic()))
            try:
                data = self.connection.recv(65536)
            except TimeoutError:
                break
            if not data:
                break
            self.buffer += data
        threads = [
            dict(busy=t.get("busy"), state=t.get("state"), approval=bool(t.get("approval")),
                 draft=bool(t.get("draft")), messages=len(t.get("history", [])))
            for t in self.last.get("threads", [])
        ]
        raise AssertionError(
            f"Timed out or disconnected waiting for {label}. "
            f"Models={len(self.last.get('models', []))}, threads={threads}"
        )

    def thread(self, index, label, predicate, timeout=5):
        def matches(state):
            threads = state.get("threads", [])
            return index < len(threads) and predicate(threads[index])

        return self.wait(label, matches, timeout)["threads"][index]


class Service:
    def __init__(self, root, env, quiet=False, daemon=None):
        self.root = root
        self.env = dict(env, XDG_DATA_HOME=str(root))
        self.quiet = quiet
        self.daemon = daemon or DAEMON

    def __enter__(self):
        self.process = subprocess.Popen(
            [self.daemon], env=self.env, start_new_session=True,
            stderr=subprocess.DEVNULL if self.quiet else None,
        )
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            os.killpg(self.process.pid, signal.SIGTERM)
            try:
                self.process.wait(3)
            except subprocess.TimeoutExpired:
                os.killpg(self.process.pid, signal.SIGKILL)
                self.process.wait(3)

    def connect(self):
        deadline = time.monotonic() + 5
        address = self.root / "bloody/service.sock"
        with socket.socket(socket.AF_UNIX) as connection:
            while time.monotonic() < deadline and self.process.poll() is None:
                try:
                    connection.connect(str(address))
                    return Client(connection.dup())
                except (FileNotFoundError, ConnectionRefusedError):
                    time.sleep(0.02)
        raise AssertionError(f"Can't connect to daemon. Exit status={self.process.poll()}")


def wait_for(description, predicate, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.01)
    raise AssertionError(f"Timed out waiting for {description}")


def install_provider(root, filename, env):
    bin_dir = root / "bin"
    bin_dir.mkdir()
    # Claude Code gets a stand-in too, so no test can reach a real account. It starts signed out.
    fake = Path(__file__).resolve().with_name("fake_claude.py")
    for name, command in (("codex", [filename]), ("claude", [fake, root])):
        launcher = bin_dir / name
        line = shlex.join([sys.executable, *map(str, command)])
        launcher.write_text(f"#!/bin/sh\nexec {line} \"$@\"\n")
        launcher.chmod(0o700)
    # Test work must not reach the notifications of whoever runs it.
    return dict(env, PATH=str(bin_dir) + os.pathsep + env.get("PATH", ""),
                DBUS_SESSION_BUS_ADDRESS=f"unix:path={root}/no-bus")


def fake_env(root):
    return install_provider(root, Path(__file__).resolve(), dict(os.environ, BLOODY_FAKE_CODEX=str(root)))


def requests(root):
    filename = root / "requests.jsonl"
    if not filename.exists():
        return []
    lines = filename.read_text().split("\n")
    return [json.loads(line) for line in lines[:-1]]


def provider(root):
    assert sys.argv[1:4] == ["app-server", "--listen", "stdio://"]
    bindings = {}
    ongoing = {}
    approvals = {}
    calls = {}
    experimental = False
    output_lock = threading.Lock()

    def emit(**fields):
        with output_lock:
            print(json.dumps(fields), flush=True)

    def result(req, **fields):
        emit(id=req["id"], result=fields)

    def turn_event(session, turn_id, state):
        turn = {"id": turn_id, "items": [], "status": state, "error": None}
        method = "started" if state == "inProgress" else "completed"
        emit(method=f"turn/{method}", params={"threadId": session, "turn": turn})

    def item_event(method, session, turn_id, **fields):
        emit(method=f"item/{method}", params=dict(threadId=session, turnId=turn_id, **fields))

    def message_item(session, turn_id, phase, first, full=None):
        item_id = f"{phase}-{turn_id}"
        item = {"type": "agentMessage", "id": item_id, "text": "", "phase": phase}
        item_event("started", session, turn_id, item=item, startedAtMs=1000)
        item_event("agentMessage/delta", session, turn_id, itemId=item_id, delta=first)
        if full is not None:
            item_event("completed", session, turn_id, item=dict(item, text=full), completedAtMs=1001)

    def fail(session, turn_id, message, info=None):
        turn = {"id": turn_id, "items": [], "status": "failed",
                "error": {"message": message, "codexErrorInfo": info}}
        emit(method="turn/completed", params={"threadId": session, "turn": turn})

    def finish(session, turn_id, reply):
        item = {"type": "agentMessage", "id": f"final_answer-{turn_id}",
                "text": reply, "phase": "final_answer"}
        item_event("completed", session, turn_id, item=item, completedAtMs=1001)
        turn_event(session, turn_id, "completed")

    def gated_interrupt(message, session, turn_id):
        (root / f"interrupt {message}").touch()
        wait_for(f"release {message}", (root / f"release {message}").exists)
        turn_event(session, turn_id, "interrupted")

    for line in sys.stdin:
        req = json.loads(line)
        with (root / "requests.jsonl").open("a") as log:
            log.write(json.dumps(req) + "\n")
        method = req.get("method")
        params = req.get("params", {})
        if method == "initialize":
            experimental = params.get("capabilities", {}).get("experimentalApi", False)
            result(req, userAgent="codex/mock", codexHome=str(root),
                   platformFamily="unix", platformOs="linux")
        elif method == "initialized":
            continue
        elif method == "account/read":
            account_file = root / "account"
            email = account_file.read_text() if account_file.exists() else ACCOUNT
            account = {"type": "chatgpt", "email": email, "planType": "plus"} if email else None
            result(req, account=account, requiresOpenaiAuth=True)
        elif method == "account/rateLimits/read":
            if (root / "no-usage").exists():
                emit(id=req["id"], error={"code": -32603, "message": "failed to fetch codex rate limits"})
                continue
            main = {"limitId": "codex", "limitName": None,
                    "primary": {"usedPercent": 18, "windowDurationMins": 300, "resetsAt": 2000000000},
                    "secondary": {"usedPercent": 104, "windowDurationMins": 10080, "resetsAt": None},
                    "credits": {"hasCredits": True, "unlimited": False, "balance": "12.50"}}
            other = {"limitId": "spark", "limitName": "Spark", "secondary": None, "credits": None,
                     "primary": {"usedPercent": 0, "windowDurationMins": None, "resetsAt": None}}
            result(req, ordinaryUsageAllowed=None, rateLimits=main,
                   rateLimitsByLimitId={"codex": main, "spark": other},
                   rateLimitResetCredits=None, accountId=None, rateLimitUpsell=None)
        elif method == "model/list":
            models = [
                {"id": name, "model": name, "description": "Fixture model", "displayName": name,
                 "hidden": False, "isDefault": i == 0, "defaultReasoningEffort": "low",
                 "supportedReasoningEfforts": [{"reasoningEffort": "low", "description": "Fast"}]}
                for i, name in enumerate(MODELS)
            ]
            result(req, data=models, nextCursor=None)
        elif method in ("thread/start", "thread/resume"):
            session = params.get("threadId") or str(uuid.uuid4())
            wait_for("a released binding", lambda: not (root / "hold-binding").exists())
            if method == "thread/resume" and (root / "expired-session").exists():
                if (root / "expired-session").read_text() == session:
                    emit(id=req["id"], error={"code": -32600,
                         "message": f"no rollout found for thread id {session}"})
                    continue
            cwd = params.get("cwd") or os.getcwd()
            sandbox = {
                "read-only": {"type": "readOnly", "networkAccess": False},
                "workspace-write": {"type": "workspaceWrite", "writableRoots": [cwd], "networkAccess": False,
                                    "excludeTmpdirEnvVar": True, "excludeSlashTmp": True},
                "danger-full-access": {"type": "dangerFullAccess"},
            }[params["sandbox"]]
            reviewer = params["approvalsReviewer"]
            if (root / "wrong-reviewer").exists():
                reviewer = "auto_review" if reviewer == "user" else "user"
            assert experimental or "dynamicTools" not in params
            bindings[session] = params
            result(req, model=params["model"], modelProvider="openai", cwd=cwd, sandbox=sandbox,
                   approvalPolicy=params["approvalPolicy"], approvalsReviewer=reviewer,
                   thread={"id": session, "sessionId": session, "preview": "", "ephemeral": False,
                           "modelProvider": "openai", "createdAt": 1000, "updatedAt": 1000,
                           "cwd": cwd, "cliVersion": "0.180.0", "source": "appServer",
                           "status": {"type": "idle"}, "projectId": "", "turns": []})
        elif method == "thread/unsubscribe":
            bindings.pop(params["threadId"], None)
            result(req, status="unsubscribed")
        elif method == "mcpServerStatus/list":
            config = bindings[params["threadId"]]["config"]
            status = "failed" if (root / "mcp-down").exists() else "connected"
            result(req, data=[dict(name=k.split(".")[1], runtimeStatus=status, tools={"echo": {"name": "echo"}})
                              for k in config], nextCursor=None)
        elif method == "turn/start":
            session = params["threadId"]
            bind = bindings[session]
            assert params["model"] == bind["model"]
            assert params["approvalPolicy"] == bind["approvalPolicy"]
            assert params["approvalsReviewer"] == bind["approvalsReviewer"]
            turn_id = str(uuid.uuid4())
            result(req, turn={"id": turn_id, "items": [], "status": "inProgress", "error": None})
            turn_event(session, turn_id, "inProgress")
            message = params["input"][0]["text"]
            if message.startswith("{"):
                package = json.loads(message)
                parts = [package.get("scheduledTask") or package.get("event") and "event", package.get("request"), package["userMessage"]]
                message, = filter(None, parts)
            ongoing[turn_id] = message
            if message == "disconnect":
                return
            if message == "expired login":
                (root / "account").write_text("")
                emit(method="account/updated", params={"authMode": None, "planType": None})
                continue
            message_item(session, turn_id, "commentary", "Checking", "Checking elsewhere")
            message_item(session, turn_id, "final_answer", "Draft")
            if message == "event" and (root / "hit-limit").exists():
                fail(session, turn_id, "Usage limit reached", "usageLimitExceeded")
                continue
            if message == "event" and (root / "hold-event").exists() or message.startswith("late "):
                continue
            if message == "drip":
                def drip(session=session, turn_id=turn_id):
                    wait_for("another word", (root / "drip").exists)
                    item_event("agentMessage/delta", session, turn_id, itemId=f"final_answer-{turn_id}", delta=" and more")
                threading.Thread(target=drip, daemon=True).start()
                continue
            if message == "fail task":
                fail(session, turn_id, "The source is offline")
                continue
            if message.startswith("build "):
                # Shaped like real Codex 0.180.0 events: output streams, then the finished item repeats it.
                def item(kind, state, done=False, **fields):
                    item_event("completed" if done else "started", session, turn_id,
                               item=dict(type=kind, id=f"{kind}-{turn_id}", status=state, **fields))
                command = dict(command="/bin/bash -lc 'make'", cwd=os.getcwd(), aggregatedOutput=None, exitCode=None)
                item("commandExecution", "inProgress", **command)
                item_event("commandExecution/outputDelta", session, turn_id,
                           itemId=f"commandExecution-{turn_id}", delta="compiling\n")
                if message == "build slowly":
                    continue
                item("commandExecution", "failed", True, **dict(command, aggregatedOutput="compiling\nno rule\n", exitCode=2))
                item_event("completed", session, turn_id,
                           item=dict(type="commandExecution", id=f"read-{turn_id}", status="completed",
                                     command="/bin/bash -lc 'cat notes.md'", cwd=os.getcwd(), aggregatedOutput="notes",
                                     exitCode=0, commandActions=[{"type": "read", "command": "cat notes.md",
                                                                 "name": "notes.md", "path": "/work/notes.md"}]))
                changes = [{"path": path, "kind": kind, "diff": ""} for path, kind in (
                    ("/work/notes.md", {"type": "add"}), ("/work/old.txt", {"type": "delete"}),
                    ("/work/a.txt", {"type": "update", "move_path": "/work/b.txt"}),
                    ("/work/notes.md", {"type": "update", "move_path": None}))]
                item("fileChange", "inProgress", changes=changes)
                item("fileChange", "declined" if message == "build declined" else "completed", True, changes=changes)
                if message == "build broken":
                    fail(session, turn_id, "The source is offline")
                    continue
            if message.startswith("gate "):
                def release(session=session, turn_id=turn_id, message=message):
                    wait_for(f"release {message}", (root / f"release {message}").exists, 20)
                    finish(session, turn_id, f"Reply to {message}")
                threading.Thread(target=release, daemon=True).start()
                continue
            if message in ("wait chief", "wait side", "hold approval", "wait restart", "hold normal"):
                if message == "hold approval":
                    approval_id = "cmd:reusable"
                    approvals[approval_id] = (session, turn_id)
                    emit(id=approval_id, method="item/commandExecution/requestApproval",
                         params={"threadId": session, "turnId": turn_id, "itemId": f"cmd-{turn_id}",
                                 "startedAtMs": 1000, "command": "echo simulated", "cwd": os.getcwd(),
                                 "availableDecisions": ["accept", "decline", "cancel"]})
                continue
            chained = message == "event" and (root / "chain").exists()
            if message == "chain" or chained:
                (root / "chain").touch()
                message = delegate("Link", "quick task")
            if message.startswith(("delegate ", "ask ", "list ", "repeat ", "schedules ", "change ")):
                word, _, arguments = message.partition(" ")
                tool = {"delegate": "start_thread", "ask": "ask_bot", "list": "list_bots",
                        "repeat": "schedule", "schedules": "list_schedules", "change": "change_schedule"}[word]
                assert tool in [t["name"] for t in bind["dynamicTools"]]
                call_id = f"call-{turn_id}"
                calls[call_id] = (session, turn_id, message)
                emit(id=call_id, method="item/tool/call",
                     params={"threadId": session, "turnId": turn_id, "callId": call_id,
                             "namespace": None, "tool": tool, "arguments": json.loads(arguments)})
                continue
            finish(session, turn_id, f"Reply to {message}")
        elif method == "turn/interrupt":
            session = params["threadId"]
            turn_id = params["turnId"]
            message = ongoing[turn_id]
            result(req)
            if message.startswith("late "):
                # The model asked for this just before it was interrupted.
                calls[f"call-{turn_id}"] = (session, turn_id, message)
                emit(id=f"call-{turn_id}", method="item/tool/call",
                     params={"threadId": session, "turnId": turn_id, "callId": f"call-{turn_id}", "namespace": None,
                             "tool": "schedule", "arguments": json.loads(message.partition(" repeat ")[2])})
            elif message in ("wait chief", "wait side"):
                threading.Thread(target=gated_interrupt, args=(message, session, turn_id), daemon=True).start()
            else:
                turn_event(session, turn_id, "interrupted")
        elif method is None and req["id"] in approvals:
            assert req["result"]["decision"] == "decline"
            approvals.pop(req["id"])
        elif method is None and req["id"] in calls:
            session, turn_id, message = calls.pop(req["id"])
            if message.startswith("late "):
                turn_event(session, turn_id, "interrupted")
                continue
            if not req["result"]["success"]:
                (root / "chain").unlink(missing_ok=True)
            assert req["result"]["contentItems"][0]["type"] == "inputText"
            finish(session, turn_id, f"Reply to {message}")
        else:
            raise AssertionError(f"Unexpected provider method {method}")


def connected(client):
    return client.wait("Codex discovery", lambda w: w["models"] == MODELS and w["connected"])


def configure(client, index, mode, model=MODELS[0]):
    client.command("settings", index=index, model=model, mode=mode)
    return client.thread(index, f"{mode} settings", lambda t:
                         t["model"] == model and t["permission"] == mode and not t["pending_settings"])


def acknowledge_fresh(client, index, thread):
    if thread["fresh_required"]:
        client.command("fresh", index=index)
        client.thread(index, "approval to start fresh", lambda t: not t["fresh_required"])


def onboard(client):
    client.command("send", "ChiefPreference")
    client.command("send", "ChiefPurpose")
    client.wait("onboarding completion", lambda w: w["onboarding"] == 2)


def reply(client, text, index=0):
    client.command("send", text, index=index)
    return client.thread(index, f"reply to {text}", lambda t: not t["busy"] and
                         t.get("history") and t["history"][-1]["text"] == f"Reply to {text}")


def original_texts(thread):
    return [m["text"] for m in thread["history"]]


def isolation(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("new", "Atlas", role="SpecialistRole")
        configure(client, 1, "AskMe", MODELS[1])
        client.command("side", "Chief Side")
        client.command("side", "Atlas Side", index=1)
        client.wait("both side threads", lambda w: len(w["threads"]) == 4)
        client.command("remember", "nebula specialist-only code", index=3)
        client.command("remember", "telescope reference", index=1)
        client.command("remember", "catalog reference", index=3)
        saved = client.thread(1, "specialist memory", lambda t: len(t["memory"]) == 3)["memory"]
        client.command("remember", "nebula chief-only code")
        client.thread(0, "chief memory", lambda t: len(t["memory"]) >= 3)
        chief = reply(client, "nebula chief")
        atlas = reply(client, "nebula atlas", 3)
        unrelated = reply(client, "unrelated lookup", 1)
        assert client.last["threads"][2]["history"] == []
        assert "nebula atlas" not in original_texts(unrelated)
        assert "nebula chief" not in original_texts(atlas)
        assert len({chief["session"], atlas["session"], unrelated["session"]}) == 3

        calls = requests(root)
        binds = [r["params"] for r in calls if r.get("method") == "thread/start"]
        turns = [r["params"] for r in calls if r.get("method") == "turn/start"]
        assert len(binds) == len(turns) == 3
        assert [r["approvalsReviewer"] for r in binds] == ["auto_review", "user", "user"]
        assert all(r["approvalPolicy"] == "on-request" for r in binds)
        assert [r["sandboxPolicy"]["type"] for r in turns] == ["workspaceWrite"] * 3
        chief_context = json.loads(turns[0]["input"][0]["text"])
        atlas_context = json.loads(turns[1]["input"][0]["text"])
        assert "nebula chief-only code" in chief_context["privateMemory"]
        assert "Preferred name: ChiefPreference" in chief_context["privateMemory"]
        assert atlas_context["privateMemory"] == ["nebula specialist-only code"]
        assert all("ChiefPreference" not in r["developerInstructions"] for r in binds)
        assert "SpecialistRole" in binds[1]["developerInstructions"]
        assert turns[2]["input"][0]["text"] == "unrelated lookup"
        assert "Checking elsewhere" not in original_texts(chief)

        client.command("forget", index=3, id=saved[0]["id"])
        thread = client.thread(1, "deleted memory", lambda t: len(t["memory"]) == 2)
        assert thread["memory"] == saved[1:]
        acknowledge_fresh(client, 1, thread)
        new_thread = reply(client, "nebula again", 1)
        assert new_thread["session"] != unrelated["session"]
        turns = [r for r in requests(root) if r.get("method") == "turn/start"]
        assert turns[-1]["params"]["input"][0]["text"] == "nebula again"
    with Service(root, env) as service, service.connect() as client:
        restored = connected(client)["threads"]
        assert restored[1]["memory"] == saved[1:]
        assert restored[3]["memory"] == []
        client.command("remember", "astronomy reference", index=1)
        added = client.thread(1, "new memory after restart", lambda t: len(t["memory"]) == 3)
        assert added["memory"][-1]["id"] > saved[-1]["id"]


def delegate(title, task):
    return "delegate " + json.dumps({"title": title, "task": task})


def tool_answers(root):
    return [r["result"]["success"] for r in requests(root)
            if str(r.get("id", "")).startswith("call-")]


def turn_inputs(root):
    return [r["params"]["input"][0]["text"] for r in requests(root) if r.get("method") == "turn/start"]


def reports(root):
    packages = [json.loads(text) for text in turn_inputs(root) if text.startswith("{")]
    return [p["sideThreadResults"].strip() for p in packages if p.get("event")]


def reported(client, count, index=0):
    """Wait until a bot has posted this many conclusions by itself."""
    return client.thread(index, f"{count} conclusions", lambda t: not t["busy"] and not t["wake"] and
                         original_texts(t).count("Reply to event") == count)


def settle(client, root, op="inspect"):
    """Give the service a chance to start an unwanted turn, then return the number of turns."""
    for _ in range(2):
        client.command(op)
        client.wait("a published state", lambda w: True)
        time.sleep(0.1)
    return len(turn_inputs(root))


def bot_threads(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "AskMe")
        client.command("send", delegate("Vendors", "compare vendors"))
        main = reported(client, 1)
        side = client.last["threads"][1]
        assert side["name"] == "Vendors" and side["parent"] == 1
        assert side["permission"] == "AskMe" and side["model"] == MODELS[0]
        assert original_texts(side) == ["compare vendors", "Reply to compare vendors"]
        assert not side["history"][0]["mine"]
        card = {"mine": False, "text": "Vendors", "thread": 2, "from": 0, "schedule": 0, "files": [],
                "ended": "", "unfinished": False}
        assert card in main["history"] and main["history"][-1]["text"] == "Reply to event"
        assert not any(m["mine"] for m in main["history"][-2:])
        assert reports(root) == ["Vendors · completed\nReply to compare vendors"]
        binds = [r["params"] for r in requests(root) if r.get("method") == "thread/start"]
        names = [[t["name"] for t in b["dynamicTools"]] for b in binds]
        assert names == [["start_thread", "list_bots", "ask_bot", "schedule", "list_schedules", "change_schedule"],
                         ["list_bots", "ask_bot"]]

        reply(client, "what did it find")
        assert not json.loads(turn_inputs(root)[-1])["sideThreadResults"]
        reply(client, "a follow-up in the thread", 1)
        assert len(reports(root)) == 1, "A user's own exchange in a thread woke the bot"

        client.command("send", delegate("", "no title"))
        client.thread(0, "a refused thread", lambda t: not t["busy"] and "no title" in t["history"][-1]["text"]
                      and not t["history"][-1]["mine"])
        assert len(client.last["threads"]) == 2
        assert tool_answers(root) == [True, False]

        for i in range(5):
            text = delegate(f"Slow {i}", "wait side")
            client.command("send", text)
            client.thread(0, f"slow thread {i}", lambda t: not t["busy"] and t["history"][-1]["text"] == f"Reply to {text}")
        assert len(client.last["threads"]) == 6
        assert tool_answers(root)[-5:] == [True] * 4 + [False]
    with Service(root, env) as service, service.connect() as client:
        assert card in connected(client)["threads"][0]["history"]
        reported(client, 2)
        interrupted = reports(root)[-1]
        assert interrupted.count("· interrupted\nInterrupted.") == 4, "Threads lost in a restart went unreported"


def conclusions(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("send", delegate("Outage", "fail task"))
        reported(client, 1)
        assert client.last["threads"][1]["state"] == "failed"
        assert reports(root) == ["Outage · failed\nFailed. The source is offline."]

        # The user's retry inside the thread still answers the bot's task.
        reply(client, "try again", 1)
        reported(client, 2)
        assert reports(root)[-1] == "Outage · completed\nReply to try again"

        # Outcomes that arrive during a turn share one report, and the user's turn comes first.
        for name in ("one", "two"):
            client.command("send", delegate(name, f"gate {name}"))
            client.thread(0, f"thread {name}", lambda t: not t["busy"] and name in t["history"][-1]["text"])
        client.command("send", "gate chief")
        client.thread(0, "a busy bot", lambda t: t["busy"] and t["draft"] == "Draft")
        for name in ("one", "two"):
            (root / f"release gate {name}").touch()
        client.wait("two finished threads", lambda w: w["threads"][0]["busy"] and
                    all(t["state"] == "completed" for t in w["threads"][2:]))
        assert len(reports(root)) == 2
        (root / "release gate chief").touch()
        texts = original_texts(reported(client, 3))
        assert texts[-2:] == ["Reply to gate chief", "Reply to event"]
        assert reports(root)[-1].count("· completed") == 2

        # Stopping a thread is the user's own news. It costs no turn and travels with the next message.
        client.command("send", delegate("Halted", "wait side"))
        client.wait("a thread to stop", lambda w: len(w["threads"]) == 5 and w["threads"][4]["draft"] == "Draft"
                    and not w["threads"][0]["busy"])
        turns = len(turn_inputs(root))
        client.command("stop", index=4)
        (root / "release wait side").touch()
        client.thread(4, "a stopped thread", lambda t: t["state"] == "interrupted" and not t["busy"])
        assert settle(client, root) == turns
        reply(client, "carry on")
        assert json.loads(turn_inputs(root)[-1])["sideThreadResults"].strip().startswith("Halted · interrupted\nThe user stopped")

        # A report that hits the allowance shows the blocker once and doesn't keep trying.
        (root / "hit-limit").touch()
        client.command("send", delegate("Limited", "quick task"))
        blocked = client.thread(0, "a blocked report", lambda t: t["state"] == "waiting" and not t["busy"])
        assert "usage limit" in blocked["status"]
        turns = len(turn_inputs(root))
        assert settle(client, root) == turns
        (root / "hit-limit").unlink()

        # Each report could start more threads, so one message allows only so many.
        reply(client, "reset")
        client.command("send", "chain")
        client.wait("a refused ninth thread", lambda w: tool_answers(root)[-1:] == [False] and
                    not any(t["busy"] or t["wake"] for t in w["threads"]), 15)
        assert tool_answers(root)[-9:] == [True] * 8 + [False]
        turns = len(turn_inputs(root))
        assert settle(client, root) == turns


def report_recovery(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("send", delegate("Slow", "wait side"))
        main = client.thread(0, "a handed-off task", lambda t: not t["busy"] and t["session"] and "wait side" in t["history"][-1]["text"]
                             and not t["history"][-1]["mine"])
        client.thread(1, "running work", lambda t: t["draft"] == "Draft")
    (root / "expired-session").write_text(main["session"])
    with Service(root, env) as service, service.connect() as client:
        fault = client.thread(0, "a report that needs a fresh session", lambda t: t["fresh_required"])
        assert fault["wake"] and not fault["retry_pending"]
        assert not reports(root)
        assert len(turn_inputs(root)) == settle(client, root)
        client.command("fresh")
        reported(client, 1)
        assert reports(root)[0].startswith("Slow · interrupted\nInterrupted.")
        report = json.loads(turn_inputs(root)[-1])
        assert report["userMessage"] == "" and report["event"], "The report resent the user's message"
        assert any("wait side" in said["text"] and said["from"] == "user" for said in report["conversation"])


def stopped_report(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("send", delegate("Slow", "wait side"))
        client.wait("running work", lambda w: len(w["threads"]) == 2 and w["threads"][1]["draft"] == "Draft"
                    and not w["threads"][0]["busy"])
    (root / "hold-binding").touch()
    with Service(root, env) as service, service.connect() as client:
        client.thread(0, "a report opening its session", lambda t: t["busy"])
        client.command("stop")
        client.thread(0, "a stopped report", lambda t: not t["busy"] and not t["wake"])
        (root / "hold-binding").unlink()
        turns = settle(client, root)
        assert settle(client, root) == turns and not reports(root), "A stopped report started again"
        reply(client, "carry on")
        assert "Slow · interrupted" in json.loads(turn_inputs(root)[-1])["sideThreadResults"]


def unfinished_report(root, env):
    """A report the service lost halfway is given again. One the user stopped is not."""
    under_way = lambda t: t["busy"] and t["reporting"] and t["reported"] and t["draft"] == "Draft"
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        (root / "hold-event").touch()
        client.command("send", delegate("Prices", "compare prices"))
        client.thread(0, "a report to stop", under_way)
        client.command("stop")
        client.thread(0, "a stopped report", lambda t: not t["busy"])
        client.command("send", delegate("Vendors", "compare vendors"))
        client.thread(0, "a report under way", under_way)
    (root / "hold-event").unlink()
    with Service(root, env) as service, service.connect() as client:
        state = reported(client, 1)
        assert not state["reporting"] and not state["reported"]
        assert [m["text"] for m in state["history"] if m["ended"]] == ["Stopped."], "A report that is given again left a line"
        settle(client, root)
        lost = "Vendors · completed\nReply to compare vendors"
        assert reports(root) == ["Prices · completed\nReply to compare prices", lost, lost]


def late_requests(root, env):
    """What a bot asks for while its work stops, or while the other bot's settings change, is refused."""
    with Service(root, env) as service, service.connect() as client:
        team(client, "FullAccess", "FullAccess")
        client.command("send", "wait side", index=1)
        client.thread(1, "running work", lambda t: t["draft"] == "Draft")
        client.command("settings", index=1, model=MODELS[1], mode="AskMe")
        client.thread(1, "a pending change", lambda t: t["pending_settings"] and t["stopping"])
        reply(client, ask(2, "Audit", "quick task"))
        assert "changing the settings of Atlas" in tool_texts(root)[-1] and len(client.last["threads"]) == 2
        (root / "release wait side").touch()
        atlas = client.thread(1, "the new settings", lambda t: t["permission"] == "AskMe" and not t["pending_settings"])
        acknowledge_fresh(client, 1, atlas)
        reply(client, ask(2, "Audit", "quick task"))
        assert client.last["threads"][2]["permission"] == "AskMe"
        reported(client, 1)

        client.command("send", "late " + repeat("Sneaky", "x", "10:00"))
        client.thread(0, "work to stop", lambda t: t["busy"] and t["draft"] == "Draft")
        client.command("stop")
        state = client.thread(0, "stopped work", lambda t: not t["busy"])
        assert not tool_answers(root)[-1] and not state["schedules"], "A stopped turn added a schedule"


def ask(bot, title, request, context=""):
    return "ask " + json.dumps({"bot": bot, "title": title, "request": request, "context": context})


def tool_texts(root):
    return [r["result"]["contentItems"][0]["text"] for r in requests(root)
            if str(r.get("id", "")).startswith("call-")]


def team(client, *modes):
    connected(client)
    onboard(client)
    configure(client, 0, modes[0])
    for i, (name, mode) in enumerate(zip(("Atlas", "Forge", "Scout"), modes[1:]), 1):
        client.command("new", name, role=f"{name} role")
        configure(client, i, mode, MODELS[i % 2])
        client.command("remember", f"{name} private code", index=i, always=True)
    client.wait("a team", lambda w: len(w["threads"]) == len(modes))


def delegation(root, env):
    with Service(root, env) as service, service.connect() as client:
        team(client, "AskMe", "FullAccess", "ApproveForMe")
        reply(client, "list {}")
        assert tool_texts(root)[-1] == "2. Atlas: Atlas role\n3. Forge: Forge role"

        # One request goes from the chief to Atlas to Forge, and the answers come back up the same way.
        inner = ask(3, "Release", "check the redirect", "It changed on Friday.")
        client.command("send", ask(2, "Traffic", inner, "Traffic fell."))
        main = reported(client, 1)
        atlas, forge = client.last["threads"][3:]
        assert (atlas["parent"], atlas["owner"], forge["parent"], forge["owner"]) == (1, 2, 4, 3)
        assert [(m["from"], m["text"]) for m in forge["history"]] == [
            (2, "check the redirect"), (2, "It changed on Friday."), (0, "Reply to check the redirect")]
        assert atlas["history"][0]["from"] == 1 and atlas["history"][-1]["text"] == "Reply to event"
        assert sum(m["text"] == "Reply to event" for m in main["history"]) == 1, "An early acknowledgment reached the chief"
        assert reports(root) == ["Forge, Release · completed\nReply to check the redirect",
                                 "Atlas, Traffic · completed\nReply to event"]

        # Nobody's memory crosses over, and the chief's Ask me binds the whole chain.
        packages = [json.loads(t) for t in turn_inputs(root) if '"requestFrom"' in t]
        assert [p["requestFrom"] for p in packages] == ["Bloody", "Atlas"]
        assert packages[1]["sharedContext"] == "It changed on Friday."
        assert not any("private code" in t for t in turn_inputs(root))
        assert atlas["permission"] == forge["permission"] == "AskMe"
        assert (atlas["model"], forge["model"]) == (MODELS[1], MODELS[0])
        turns = [r["params"] for r in requests(root) if r.get("method") == "turn/start"]
        assert all(t["approvalsReviewer"] == "user" and t["sandboxPolicy"]["type"] == "workspaceWrite" for t in turns)

        # Asking in a circle, asking nobody and asking a bot without a model are all refused.
        client.command("send", ask(2, "Loop", ask(1, "Back", "again")))
        reported(client, 2)
        assert "circle" in tool_texts(root)[-1]
        client.command("new", "Idle", role="No model")
        for number, reason in ((1, "circle"), (99, "no bot with that number"), (len(client.last["threads"]) + 1, "no available model")):
            reply(client, ask(number, "Refused", "nothing"))
            assert reason in tool_texts(root)[-1], tool_texts(root)[-1]

        # Restricting one bot reaches work done on its behalf by others.
        count = len(client.last["threads"])
        client.command("send", ask(3, "Long job", "wait side"))
        client.wait("delegated work", lambda w: len(w["threads"]) == count + 1 and w["threads"][-1]["draft"] == "Draft"
                    and not w["threads"][0]["busy"])
        client.command("settings", index=0, model=MODELS[0], mode="ApproveForMe")
        held = client.thread(0, "a held change", lambda t: t["pending_settings"])
        assert held["permission"] == "AskMe" and client.last["threads"][-1]["permission"] == "AskMe"
        (root / "release wait side").touch()
        settled = client.wait("an applied change", lambda w: not w["threads"][0]["pending_settings"])
        assert settled["threads"][-1]["permission"] == "ApproveForMe" and settled["threads"][-1]["state"] == "interrupted"
        assert settled["threads"][0]["wake"] is False
    with sqlite3.connect(root / "bloody/workspace.sqlite") as db:
        before = db.execute("SELECT count(*) FROM messages").fetchone()
        for bot in (3, 99):
            try:
                db.execute("INSERT INTO messages VALUES (1, 999, 'bot', ?, 'forged', '{}')", (bot,))
                raise RuntimeError("A bot outside the thread could write in it")
            except sqlite3.IntegrityError:
                db.rollback()
        assert db.execute("SELECT count(*) FROM messages").fetchone() == before
    with Service(root, env) as service, service.connect() as client:
        restored = connected(client)["threads"]
        assert restored[4]["history"] == forge["history"] and restored[4]["owner"] == 3


def delegated_stop(root, env):
    with Service(root, env) as service, service.connect() as client:
        team(client, "ApproveForMe", "ApproveForMe", "ApproveForMe")
        client.command("send", ask(2, "Outer", ask(3, "Inner", "wait side")))
        client.wait("nested work", lambda w: len(w["threads"]) == 5 and w["threads"][4]["draft"] == "Draft"
                    and not any(t["busy"] for t in w["threads"][:4]))
        # Stopping the inner work leaves the middle bot owing an answer, so it reports what it has.
        client.command("stop", index=4)
        (root / "release wait side").touch()
        reported(client, 1)
        assert "The user stopped this work" in reports(root)[0]
        assert reports(root)[1].startswith("Atlas, Outer · completed")

        # The limit covers the whole tree, wherever the work was started.
        client.command("send", ask(2, "Pair", ask(3, "Half", "quick task")))
        reported(client, 2)
        assert [t["started"] for t in client.last["threads"]] == [2, 0, 0, 0, 0, 0, 0]


def version_one(root, env):
    """A workspace written by the first release keeps everything and gains delegation."""
    location = root / "bloody"
    location.mkdir()
    database = location / "workspace.sqlite"
    with sqlite3.connect(database) as db:
        db.executescript((Path(__file__).parent / "workspace_v1.sql").read_text())
    # An earlier upgrade ran out of space while it made the copy.
    (location / "workspace.sqlite.v1.part").write_bytes(b"SQLite format 3\0")
    for _ in range(2):
        with Service(root, env) as service, service.connect() as client:
            state = connected(client)
            chief, atlas, side = state["threads"][:3]
            assert [t["name"] for t in (chief, atlas, side)] == ["Bloody", "Atlas", "Vendors"]
            assert chief["memory"][0]["text"] == "Preferred name: Morgan"
            assert original_texts(side) == ["Compare vendors", "Atlas is cheaper"]
            assert atlas["history"][1] == {"mine": False, "text": "Vendors", "thread": 3, "from": 0, "schedule": 0, "files": [],
                                              "ended": "", "unfinished": False}
            assert side["owner"] == 0 and side["parent"] == 2 and side["session"] == "v1-side"
            assert atlas["decisions"] == [{"tool": "Command execution", "outcome": "approved"}]
        with sqlite3.connect(database) as db:
            assert db.execute("PRAGMA user_version").fetchone()[0] == SCHEMA_VERSION
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not (location / "workspace.sqlite.v1.part").exists()
        with sqlite3.connect(location / "workspace.sqlite.v1") as db:
            assert db.execute("PRAGMA user_version").fetchone()[0] == 1
            assert db.execute("SELECT count(*) FROM messages").fetchone()[0] == 5
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        client.command("send", ask(2, "First hand-off", "say hello"))
        reported(client, 1)
        started = [r["params"] for r in requests(root) if r.get("method") == "thread/start"]
        assert len(started) == 2 and not any(r.get("method") == "thread/resume" for r in requests(root)), \
            "A session without the new tools was reused"
        first = json.loads(turn_inputs(root)[0])
        assert {"from": "user", "text": "Plan the launch"} in first["conversation"]
    # A damaged workspace must stay as it was.
    with sqlite3.connect(database) as db:
        db.executescript("PRAGMA foreign_keys=OFF; PRAGMA user_version=1; UPDATE threads SET bot_id=77 WHERE id=3")
    with Service(root, env, quiet=True) as service:
        assert service.process.wait(5) != 0
    with sqlite3.connect(database) as db:
        assert db.execute("PRAGMA user_version").fetchone()[0] == 1


class Notifications:
    """A session bus of its own, with a server that records what it is asked to show."""

    def __enter__(self):
        self.process = subprocess.Popen([DAEMON.parent / "notifications"], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE,
                                        stderr=subprocess.DEVNULL, text=True)
        self.address = json.loads(self.process.stdout.readline())["address"]
        self.calls = []
        threading.Thread(target=lambda: self.calls.extend(map(json.loads, self.process.stdout)), daemon=True).start()
        return self

    def __exit__(self, *_):
        self.process.stdin.close()
        self.process.wait(5)

    def shown(self):
        return [(c["title"], c["body"]) for c in self.calls if c["method"] == "Notify"]

    def expect(self, count, title, body):
        wait_for(f"notification {count}, got {self.calls}", lambda: len(self.shown()) >= count)
        assert self.shown()[count - 1:] == [(title, body)], self.shown()
        return [c["id"] for c in self.calls if c["method"] == "Notify"][-1]

    def closed(self, number):
        wait_for(f"notification {number} to go, got {self.calls}", lambda: {"method": "CloseNotification", "id": number} in self.calls)

    def click(self, number, token=""):
        self.process.stdin.write(f"open {number} {token}\n")
        self.process.stdin.flush()


def notifications(root, env):
    # The service opens the window that is installed beside it.
    installed = root / "installed"
    installed.mkdir()
    shutil.copy(DAEMON, installed / "bloodyd")
    window = installed / "bloody"
    window.write_text(f'#!/bin/sh\necho "$* $XDG_ACTIVATION_TOKEN" > "{root}/opened"\n')
    window.chmod(0o700)
    with Notifications() as desktop, \
            Service(root, dict(env, DBUS_SESSION_BUS_ADDRESS=desktop.address), daemon=installed / "bloodyd") as service:
        with service.connect() as client:
            team(client, "AskMe", "AskMe", "AskMe")
            # Looking at the window is enough.
            client.command("focus", "active")
            reply(client, "seen")
            settle(client, root)
            assert not desktop.shown()
            # Work in progress and acknowledgments are not news. The conclusion is, once.
            client.command("focus", "")
            client.command("send", ask(2, "Checks", "gate side"))
            client.wait("delegated work", lambda w: w["threads"][-1]["draft"] == "Draft" and not w["threads"][0]["busy"])
            assert not desktop.shown()
            (root / "release gate side").touch()
            reported(client, 1)
            first = desktop.expect(1, "Bloody", "Reply to event")
            # Coming back to the conversation clears it.
            client.command("focus", "active")
            desktop.closed(first)
            client.command("focus", "")
            client.command("send", "fail task", index=1)
            second = desktop.expect(2, "Atlas", client.thread(1, "a failure", lambda t: t["state"] == "failed")["status"])
            # A click reaches the open window.
            desktop.click(second, "t&1")
            desktop.closed(second)
            reply(client, "use <b> & go")
            desktop.expect(3, "Bloody", "Reply to use &lt;b&gt; &amp; go")
            assert client.opened == {"open": 1, "side": 0, "token": "t%261"}
            # What the user stops needs no notification.
            client.command("send", "wait restart", index=1)
            client.thread(1, "work to stop", lambda t: t["draft"])
            client.command("stop", index=1)
            client.thread(1, "a stop", lambda t: not t["busy"])
            client.command("send", ask(3, "Risky", "hold approval"))
            client.wait("a request for approval", lambda w: w["threads"][-1]["approval"])
        # With the window closed, a decision opens the thread that needs it.
        third = desktop.expect(4, "Forge needs your approval", f"Command execution\necho simulated\nDirectory: {root}/bloody/work")
        assert desktop.calls[-1]["action"] == "default"
        desktop.click(third, "token-3")
        assert wait_for("a new window", lambda: (root / "opened").exists() and (root / "opened").read_text()) == \
            "--open 0 4 token-3\n"
        with service.connect() as client:
            state = client.wait("the pending decision", lambda w: w["threads"][-1]["approval"])
            client.command("answer", "decline", index=4, token=state["threads"][-1]["approval"])
            desktop.closed(third)
        assert len(desktop.shown()) == 4


class Clock:
    """Moves the service's clock. It looks again at the next event, or when an alarm goes off."""

    def __init__(self, root, env):
        self.file = root / "offset"
        self.env = dict(env, BLOODY_CLOCK_OFFSET=str(self.file), TZ="Europe/Berlin")
        self.offset = 0

    def set(self, *local):
        moment = datetime(*local, tzinfo=ZoneInfo("Europe/Berlin"))
        self.file.write_text(str(math.ceil(moment.timestamp() - time.time())))


def repeat(title, task, at, days=None):
    return "repeat " + json.dumps(dict(title=title, task=task, time=at, **({"days": days} if days else {})))


def runs(schedule):
    return [(r["at"], r["outcome"]) for r in schedule["runs"]]


def schedules(root, env):
    clock = Clock(root, env)
    clock.set(2027, 3, 1, 8, 0)  # A Monday.
    with Notifications() as desktop, \
            Service(root, dict(clock.env, DBUS_SESSION_BUS_ADDRESS=desktop.address)) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        main = reply(client, repeat("Morning review", "review the inbox", "09:00", ["Mon", "Tue", "Wed", "Thu", "Fri"]))
        plan = main["schedules"][0]
        assert (plan["minute"], plan["days"], plan["next_at"]) == (540, 31, "Mon 1 Mar, 09:00")
        assert [m["text"] for m in main["history"] if m["schedule"]] == ["Morning review"]
        assert "Weekdays at 09:00" in tool_texts(root)[-1]
        for wrong in (repeat("Bad", "x", "25:00"), repeat("Bad", "x", "9"), repeat("Bad", "x", "09:00", ["Someday"]), repeat("", "x", "09:00")):
            reply(client, wrong)
            assert not requests(root)[-1].get("result", {}).get("success"), wrong
        wait_for("news of the last reply", lambda: any("&quot;title&quot;: &quot;&quot;" in body for _, body in desktop.shown()))
        desktop.calls.clear()

        # Due work runs by itself once, and says how the previous run ended.
        def advance(*local):
            clock.set(*local)
            client.command("focus", "")
            client.command("schedule", "look", id=1)

        advance(2027, 3, 1, 9, 0, 1)
        first = client.thread(0, "the first run", lambda t: runs(t["schedules"][0]) == [("Mon 1 Mar, 09:00", "Completed")])
        assert first["schedules"][0]["next_at"] == "Tue 2 Mar, 09:00" and first["schedules"][0]["runs"][0]["result"] == "Reply to review the inbox"
        assert desktop.expect(1, "Bloody", "Reply to review the inbox")
        package = json.loads(turn_inputs(root)[-1])
        assert package["scheduledTask"] == "review the inbox" and "lastRun" not in package and package["userMessage"] == ""
        turns = len(turn_inputs(root))
        advance(2027, 3, 1, 9, 30)
        assert settle(client, root) == turns, "One due time ran twice"
        advance(2027, 3, 2, 9, 0, 2)
        client.thread(0, "the second run", lambda t: len(t["schedules"][0]["runs"]) == 2 and not t["busy"])
        last = json.loads(turn_inputs(root)[-1])["lastRun"]
        assert last["outcome"] == "Completed" and last["result"] == "Reply to review the inbox"

        # A clock set back doesn't repeat a due time.
        turns = len(turn_inputs(root))
        advance(2027, 3, 2, 8, 0)
        advance(2027, 3, 2, 9, 1)
        assert settle(client, root) == turns, "A due time ran again after the clock went back"

        # Only the user can add or resume one. A schedule can't make more of them.
        reply(client, repeat("Spawner", repeat("Child", "x", "10:00"), "10:00"))
        client.command("schedule", "run", id=2)
        client.thread(0, "a refused schedule", lambda t: len(t["schedules"][1]["runs"]) == 1 and not t["busy"])
        assert "Only the user" in tool_texts(root)[-1] and len(client.last["threads"][0]["schedules"]) == 2
        reply(client, 'change {"id": 2, "state": "Stopped"}')
        client.command("schedule", "resume", id=2)
        client.command("schedule", "pause", id=1)
        state = client.thread(0, "a paused schedule", lambda t: t["schedules"][0]["state"] == "Paused")
        assert state["schedules"][1]["state"] == "Stopped"
        reply(client, "schedules {}")
        assert tool_texts(root)[-1].startswith("1. Morning review. Weekdays at 09:00, paused.") and "Spawner" not in tool_texts(root)[-1]

        # Days that pass during a pause were not missed.
        turns = len(turn_inputs(root))
        advance(2027, 3, 4, 9, 0, 30)
        assert settle(client, root) == turns
        client.command("schedule", "resume", id=1)
        state = client.thread(0, "a resumed schedule", lambda t: t["schedules"][0]["state"] == "Active" and t["schedules"][0]["next"])
        assert state["schedules"][0]["next_at"] == "Fri 5 Mar, 09:00" and len(state["schedules"][0]["runs"]) == 2

        # A busy bot finishes first. The alarm wakes the service without any other event.
        reply(client, repeat("Handover", "gate nightly", "17:00"))
        clock.set(2027, 3, 4, 16, 59, 58)
        client.command("schedule", "look", id=1)
        client.thread(0, "work started by the alarm", lambda t: t["busy"] and t["schedules"][2]["runs"], timeout=8)
        (root / "release gate nightly").touch()
        client.thread(0, "the alarm's work", lambda t: runs(t["schedules"][2]) == [("Thu 4 Mar, 17:00", "Completed")])


def clock_and_sleep(root, env):
    clock = Clock(root, env)
    clock.set(2027, 3, 26, 8, 0)  # The Friday before daylight saving time.
    with Service(root, clock.env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        reply(client, repeat("Backup", "wait restart", "02:30"))
        client.command("schedule", "run", id=1)
        client.thread(0, "an unfinished run", lambda t: t["draft"] == "Draft")
    # The service stops mid-run and stays off over the weekend.
    clock.set(2027, 3, 29, 9, 0)
    with Notifications() as desktop, \
            Service(root, dict(clock.env, DBUS_SESSION_BUS_ADDRESS=desktop.address)) as service, service.connect() as client:
        connected(client)
        client.command("schedule", "look", id=1)
        plan = client.thread(0, "missed runs", lambda t: len(t["schedules"][0]["runs"]) == 4)["schedules"][0]
        # 02:30 doesn't exist on Sunday, so it moves an hour.
        assert runs(plan) == [("Fri 26 Mar, 08:00", "Interrupted"), ("Sat 27 Mar, 02:30", "Missed"),
                              ("Sun 28 Mar, 03:30", "Missed"), ("Mon 29 Mar, 02:30", "Missed")], runs(plan)
        wait_for("news of missed work", lambda: ("Bloody, Backup", "Missed Mon 29 Mar, 02:30") in desktop.shown())
        assert sum("Missed" in body for _, body in desktop.shown()) == 1
        turns = len(turn_inputs(root))
        assert settle(client, root) == turns, "Missed work ran without being asked"
        client.command("schedule", "run", id=1)
        client.thread(0, "a run by hand", lambda t: t["draft"] == "Draft")
        assert json.loads(turn_inputs(root)[-1])["lastRun"]["outcome"] == "Missed"
        client.command("stop")
        stopped = client.thread(0, "a stopped run", lambda t: not t["busy"] and t["schedules"][0]["runs"][-1]["outcome"] != "Running")
        assert stopped["schedules"][0]["runs"][-1]["outcome"] == "Interrupted"
    # Starting shortly after the due time still counts.
    clock.set(2027, 3, 30, 2, 50)
    # Being signed out or offline at first doesn't lose the run.
    account = (root / "account").read_text() if (root / "account").exists() else ACCOUNT
    (root / "account").write_text("")
    with Service(root, clock.env) as service, service.connect() as client:
        client.wait("a refused connection", lambda w: not w["connected"] and "…" not in w["connection"])
        (root / "account").write_text(account)
        clock.set(2027, 3, 30, 2, 52)
        client.command("schedule", "look", id=1)
        late = client.thread(0, "a late run", lambda t: t["draft"] == "Draft")
        assert late["schedules"][0]["runs"][-1]["at"] == "Tue 30 Mar, 02:30"
        # 02:30 comes twice on the last Sunday of October. It counts once.
        client.command("stop")
        clock.set(2027, 11, 1, 12, 0)
        client.command("schedule", "look", id=1)
        autumn = client.thread(0, "autumn", lambda t: t["schedules"][0]["next_at"] == "Tue 2 Nov, 02:30")
        assert [r["at"] for r in autumn["schedules"][0]["runs"]][-3:] == [
            "Sat 30 Oct, 02:30", "Sun 31 Oct, 02:30", "Mon 1 Nov, 02:30"]


def streamed_text(root, env):
    """Streamed text isn't saved, so it can't be what starts scheduled work."""
    clock = Clock(root, env)
    clock.set(2027, 3, 1, 8, 0)
    with Service(root, clock.env) as service, service.connect() as client:
        team(client, "ApproveForMe", "ApproveForMe")
        reply(client, repeat("Morning review", "review the inbox", "09:00"))
        client.command("send", "drip", index=1)
        client.thread(1, "another bot's draft", lambda t: t["draft"] == "Draft")
        clock.set(2027, 3, 1, 9, 0, 1)
        (root / "drip").touch()
        client.thread(1, "a longer draft", lambda t: t["draft"] == "Draft and more")
        assert not client.last["threads"][0]["schedules"][0]["runs"], "Streamed text started a schedule"
        client.command("schedule", "look", id=1)
        client.thread(0, "the due run", lambda t: runs(t["schedules"][0]) == [("Mon 1 Mar, 09:00", "Completed")])


def portraits(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("new", "Atlas", role="Research", face=7)
        client.command("new", "Forge", role="Code")
        client.command("new", "Scout", role="Search", face=13)
        client.wait("three bots", lambda w: [t["face"] for t in w["threads"]] == [0, 7, 0, 0])
        # Changing a portrait leaves running work and the session alone.
        client.command("send", "wait restart")
        client.thread(0, "work", lambda t: t["draft"] == "Draft")
        session = client.last["threads"][0]["session"]
        client.command("portrait", "", face=12)
        state = client.thread(0, "a new portrait", lambda t: t["face"] == 12)
        assert state["busy"] and state["session"] == session and not state["fresh_required"]
        client.command("stop")
        client.thread(0, "the end of the work", lambda t: not t["busy"])
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        assert [t["face"] for t in client.last["threads"]] == [12, 7, 0, 0]


def new_bot_preferences(root, env):
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        onboard(client)
        client.command("new", "Chosen", role="Research", model=MODELS[1], provider="Codex", mode="AskMe")
        client.command("new", "Trusted", role="Research", model="small", provider="Claude", mode="FullAccess")
        client.command("new", "Unspecified", role="Research")
        client.command("new", "Outdated", role="Research", model="retired", provider="Codex", mode="AskMe")
        bots = client.wait("four new bots", lambda w: len(w["threads"]) == 5)["threads"][1:]
        assert [(t["provider"], t["model"], t["permission"]) for t in bots] == [
            ("Codex", MODELS[1], "AskMe"), ("Claude", "small", "FullAccess"),
            ("Codex", "", "ApproveForMe"), ("Codex", "", "AskMe")]
        reply(client, "ready at once", 1)


def tool_views(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        done = reply(client, "build it")
        assert [m["files"] for m in done["history"][-2:]] == [["/work/b.txt", "/work/notes.md"], []]
        assert done["history"][-1]["text"] == "Reply to build it", "The files came after the reply"
        steps = lambda t, at=-1: [(x["kind"], x["line"], x["state"]) for x in t["work"][at]["steps"]]
        make = ("Command", "/bin/bash -lc 'make'", "failed")
        assert steps(done) == [("Note", "Checking elsewhere", "completed"), make,
                               ("Read", "/work/notes.md", "completed"),
                               ("Edit", "/work/old.txt\n/work/b.txt\n/work/notes.md", "completed")]
        work = done["work"][-1]
        assert (work["title"], work["outcome"]) == ("build it", "completed") and work["ended"] >= work["at"] > 0
        ran = work["steps"][1]
        assert (ran["output"], ran["exit"]) == ("compiling\nno rule\n", "2") and ran["at"] >= work["at"]
        cards = lambda t: sum(bool(m["files"]) for m in t["history"])
        assert cards(reply(client, "build declined")) == 1, "A declined change was shown"
        client.command("send", "build broken")
        broken = client.thread(0, "a failed turn", lambda t: t["state"] == "failed")
        assert cards(broken) == 2, "Files changed before a failure are missing"
        # Output is live, and stopping doesn't leave a command running.
        client.command("send", "build slowly")
        client.thread(0, "live output", lambda t: t["busy"] and [s["output"] for s in t["work"][-1]["steps"][-1:]] == ["compiling\n"])
        client.command("stop")
        stopped = client.thread(0, "a stopped command", lambda t: not t["busy"])
        assert steps(stopped)[-1] == (make[0], make[1], "interrupted")
        assert [x["outcome"] for x in stopped["work"][-4:]] == ["completed", "completed", "failed", "stopped"]
    with Service(root, env) as service, service.connect() as client:
        assert connected(client)["threads"][0]["work"] == stopped["work"], "The timeline changed in a restart"


def usage(root, env):
    with Service(root, env) as service, service.connect() as client:
        assert connected(client)["usage"]["state"] == ""
        client.command("usage")
        report = client.wait("usage", lambda w: w["usage"]["state"])["usage"]
        assert report == {"state": "ready", "reason": "", "credits": "12.50", "limits": [
            {"name": "", "left": 82, "minutes": 300, "resets_at": 2000000000},
            {"name": "", "left": 0, "minutes": 10080, "resets_at": 0},
            {"name": "Spark", "left": 100, "minutes": 0, "resets_at": 0}]}
        (root / "no-usage").touch()
        client.command("usage")
        report = client.wait("a usage error", lambda w: w["usage"]["state"] == "failed")["usage"]
        assert report["reason"] == "Couldn’t load usage from Codex." and not report["limits"]
    with Service(root, env) as service, service.connect() as client:
        assert connected(client)["usage"]["state"] == ""


def claude_log(root):
    filename = root / "claude.jsonl"
    return [json.loads(line) for line in filename.read_text().splitlines()] if filename.exists() else []


def claude_ready(client, account="claude@example.org"):
    def ready(w):
        return w["claude"]["connected"] and w["claude"]["account"] == account

    # Codex may have been slower, in which case nothing more is coming.
    return client.last if client.last and ready(client.last) else client.wait("Claude discovery", ready)


def use_claude(client, index, mode, model="large"):
    client.command("settings", index=index, model=model, mode=mode, provider="Claude")
    return client.thread(index, f"Claude with {mode}", lambda t: t["provider"] == "Claude" and t["model"] == model
                         and t["permission"] == mode and not t["pending_settings"])


def answered(client, index, word, choice):
    waiting = client.thread(index, f"approval of {word}", lambda t: t["approval"] and word in t["action"])
    client.command("answer", choice, index=index, token=waiting["approval"])
    client.thread(index, f"{word} answered", lambda t: t["approval"] != waiting["approval"])
    return waiting["action"]


def managed_servers(root, env):
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        onboard(client)
        configure(client, 0, "AskMe")
        client.command("mcp", "save", index=0, id=0, role="Demo", command="relative")
        client.wait("bad command", lambda w: w.get("server_notice"))
        args = ["two words", 'a"b', "$(echo test)"]
        client.command("mcp", "save", index=0, id=0, role="Demo", command="/bin/echo", arguments="\n".join(args))
        server = client.wait("saved", lambda w: w.get("servers"))["servers"][0]
        key = server["key"]
        assert key.startswith("ext_") and server["args"] == args and not server["enabled"]
        client.command("mcp", "enable", token=key, index=0, id=0)
        client.wait("stale revision", lambda w: "changed" in w["server_notice"])
        client.command("mcp", "enable", token=key, index=0, id=1)
        client.wait("enabled", lambda w: w["server_revision"] == 2)
        client.command("mcp", "test", token=key, index=0, id=2)
        client.wait("Codex server test", lambda w: "Connected · echo" in w["server_notice"])
        assert not turn_inputs(root)
        session = reply(client, "first")["session"]
        config = {"command": "/bin/echo", "args": args}
        bind = next(r["params"] for r in requests(root) if r.get("method") == "thread/start" and not r["params"].get("ephemeral"))
        assert bind["config"] == {"mcp_servers." + key: config} and bind["dynamicTools"]
        (root / "mcp-down").touch()
        client.command("send", "must stay local")
        client.thread(0, "unavailable server", lambda t: not t["busy"] and "MCP" in t["status"])
        assert len(turn_inputs(root)) == 1
        (root / "mcp-down").unlink()
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        assert client.last["threads"][0]["retry_pending"]
        client.command("fresh")
        client.thread(0, "retry held prompt", lambda t: not t["busy"] and t["state"] == "completed")
        assert "must stay local" in turn_inputs(root)[-1]
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        assert reply(client, "again")["session"] != session
        assert next(r["params"] for r in requests(root) if r.get("method") == "thread/resume")["config"] == bind["config"]
        use_claude(client, 0, "AskMe")
        acknowledge_fresh(client, 0, client.last["threads"][0])
        reply(client, "hello")
        client.command("mcp", "test", token=key, index=0, id=2)
        client.wait("Claude server test", lambda w: "Claude · Connected · echo" in w["server_notice"])
        init = next(r for r in claude_log(root) if r.get("request", {}).get("mcpServers"))
        assert init["request"]["mcpServers"] == {key: dict(config, type="stdio")}
        assert init["flags"][init["flags"].index("--allowedTools") + 1] == "mcp__bloody"
        client.command("mcp", "disable", token=key, index=0, id=2)
        client.thread(0, "fresh after removal", lambda t: t["fresh_required"] and not t["session"])
        client.command("mcp", "remove", token=key, index=0, id=3)
        assert not client.wait("deleted", lambda w: w["server_revision"] == 4).get("servers")


def pasted_server_commands(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        for command, expected in (("echo 'unterminated", "quotes"),
                                  ("missing-bloody-command --version", "not found")):
            client.command("mcp", "preview", index=0, id=0, command=command)
            client.wait("invalid command", lambda w: expected in w.get("server_notice", ""))
            assert not client.last.get("servers", [])
        marker = root / "must-not-run"
        launch = f"echo 'two words' '$(touch {marker})' 'a\"b'"
        client.command("mcp", "preview", index=0, id=0, command=launch)
        notice = client.wait("resolved command", lambda w: w.get("server_notice", "").startswith("Resolved executable:"))["server_notice"]
        assert "/echo" in notice and "$(touch" in notice
        client.command("mcp", "save", index=0, id=0, command=launch + " changed", model=notice)
        client.wait("changed arguments", lambda w: "changed" in w.get("server_notice", ""))
        assert not client.last.get("servers", [])
        client.command("mcp", "save", index=0, id=0, command=launch, model=notice)
        server = client.wait("pasted command saved", lambda w: len(w.get("servers", [])) == 1)["servers"][0]
        assert server["name"] == "echo"
        assert server["command"].startswith("/") and server["command"].endswith("/echo")
        assert server["args"] == ["two words", f"$(touch {marker})", 'a"b']
        assert not server["enabled"] and not marker.exists()
        client.command("mcp", "preview", index=0, id=1, command="/bin/echo ok")
        new_notice = client.wait("preview absolute", lambda w: w.get("server_notice", "").startswith("Resolved executable:"))["server_notice"]
        client.command("mcp", "save", index=0, id=1, command="/bin/echo ok", model=new_notice)
        client.wait("duplicate auto name", lambda w: "name already exists" in w.get("server_notice", ""))
        assert len(client.last.get("servers", [])) == 1


def claude_turns(root, env):
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, env) as service:
        with service.connect() as client:
            connected(client)
            state = claude_ready(client)
            assert [m["name"] for m in state["claude"]["models"]] == ["Large", "Small"]
            onboard(client)
            # An existing bot stays on Codex until the user picks a Claude model for it.
            configure(client, 0, "AskMe")
            assert reply(client, "first")["provider"] == "Codex"
            use_claude(client, 0, "AskMe")
            acknowledge_fresh(client, 0, client.last["threads"][0])
            first = reply(client, "hello")
            assert first["session"] and not first["draft"] and not first["status"]
            again = reply(client, "again")
            assert again["session"] == first["session"]

            client.command("send", "build")
            assert answered(client, 0, "make", "accept") == "Bash\nmake"
            answered(client, 0, "make all", "decline")
            assert "Notes" in answered(client, 0, "notes.md", "accept")
            answered(client, 0, "missing.md", "accept")
            built = client.thread(0, "build", lambda t: not t["busy"])
            steps = [s for s in built["work"][-1]["steps"] if s["kind"] != "Decision"]
            shown = [(s["kind"], s["line"], s["output"], s["state"], s["exit"]) for s in steps]
            assert shown == [("Note", "Building now", "", "completed", ""),
                             ("Command", "make", "compiling\nno rule", "failed", "2"),
                             ("Command", "make all", "", "declined", ""),
                             ("Edit", str(root / "notes.md"), "", "completed", ""),
                             ("Edit", str(root / "missing.md"), "Not found", "failed", "")]
            assert [m["files"] for m in built["history"] if m.get("files")] == [[str(root / "notes.md")]]
            assert built["history"][-1]["text"] == "Reply to build"

            client.command("send", "two at once")
            answered(client, 0, "echo 1", "accept")
            answered(client, 0, "echo 2", "decline")
            client.thread(0, "both calls", lambda t: not t["busy"] and t["history"][-1]["text"] == "Reply to two at once")
            reply(client, "question")

            configured = use_claude(client, 0, "ApproveForMe", "small")
            acknowledge_fresh(client, 0, configured)
            client.command("send", "build")
            client.thread(0, "build without questions", lambda t: not t["busy"] and len(t["history"]) > 1
                          and t["history"][-1]["text"] == "Reply to build")
    turns = [e["flags"] for e in claude_log(root) if e.get("type") == "user"]
    modes = [f[f.index("--permission-mode") + 1] for f in turns]
    assert modes == ["default"] * 5 + ["auto"]
    assert "--resume" not in turns[0] and turns[1][turns[1].index("--resume") + 1] == first["session"]
    briefs = [e["request"].get("appendSystemPrompt", "") for e in claude_log(root)
              if e.get("request", {}).get("subtype") == "initialize"]
    assert any("Bloody" in b for b in briefs)
    # A restart keeps the choice and the session.
    with Service(root, env) as service, service.connect() as client:
        claude_ready(client)
        assert reply(client, "after restart")["provider"] == "Claude"


def claude_team(root, env):
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("new", "Atlas", role="Research")
        client.command("new", "Nova", role="Writing")
        client.wait("three bots", lambda w: len(w["threads"]) == 3)
        use_claude(client, 1, "ApproveForMe")
        configure(client, 2, "AskMe")
        # Codex asks Claude, which reports back.
        client.command("remember", "a secret of Atlas", index=1)
        client.command("send", "ask " + json.dumps(dict(bot=2, title="Look", request="look into it")))
        client.wait("report from Claude", lambda w: len(w["threads"]) == 4 and w["threads"][3]["report"] == "Settled"
                    and not w["threads"][0]["busy"])
        done = client.last["threads"]
        assert done[3]["provider"] == "Claude" and done[3]["history"][-1]["text"] == "Reply to look into it"
        assert done[0]["history"][-1]["text"] == "Reply to event"
        assert all("a secret of Atlas" not in json.dumps(r) for r in requests(root))
        # Claude asks Codex, whose tighter permission still applies to its part.
        client.command("send", "ask " + json.dumps(dict(bot=3, title="Write", request="write it")), index=1)
        client.wait("report from Codex", lambda w: len(w["threads"]) == 5 and w["threads"][4]["report"] == "Settled"
                    and not w["threads"][1]["busy"])
        done = client.last["threads"]
        assert done[4]["provider"] == "Codex" and done[4]["permission"] == "AskMe"
        assert done[1]["history"][-1]["text"] == "Reply to event"
        client.command("send", "ask " + json.dumps(dict(bot=2, title="Self", request="loop")), index=1)
        client.thread(1, "refused circle", lambda t: not t["busy"] and "Self" in t["history"][-1]["text"])
        assert any(e.get("failed") and "circle" in e["tool"] for e in claude_log(root))
        client.command("send", "repeat " + json.dumps(dict(title="Daily", task="check", time="09:00")), index=1)
        client.thread(1, "schedule from Claude", lambda t: not t["busy"] and t["schedules"])
        client.command("schedule", "run", index=1, id=1)
        client.thread(1, "scheduled Claude turn", lambda t: not t["busy"] and t["schedules"][0]["runs"]
                      and t["schedules"][0]["runs"][-1]["outcome"] == "Completed")


def claude_troubles(root, env):
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        claude_ready(client)
        onboard(client)
        use_claude(client, 0, "AskMe")
        first = reply(client, "hello")

        def ends(message, state, words):
            client.command("send", message)
            return client.thread(0, message, lambda t: not t["busy"] and t["state"] == state and words in t["status"])

        client.command("send", "wait")
        client.thread(0, "draft", lambda t: t["draft"] == "Working on it")
        client.command("stop")
        client.thread(0, "stopped", lambda t: not t["busy"] and t["state"] == "interrupted")
        client.command("send", "build")
        client.thread(0, "approval to stop at", lambda t: t["approval"])
        client.command("stop")
        client.thread(0, "stopped at approval", lambda t: not t["busy"] and not t["approval"] and t["state"] == "interrupted")
        client.command("send", "ignore stop")
        client.thread(0, "busy", lambda t: t["draft"] == "Busy")
        client.command("stop")
        client.thread(0, "stopped by force", lambda t: not t["busy"] and t["state"] == "interrupted", 9)
        ends("vanish", "interrupted", "Interrupted")
        refused = ends("limit", "waiting", "resets at 5pm")
        assert sum("resets at 5pm" in text for text in original_texts(refused)) == 1, "The refusal is shown twice"
        assert reply(client, "still here")["session"] == first["session"]

        (root / "claude-mode").write_text("acceptEdits")
        ends("wrong mode", "waiting", "permission")
        (root / "claude-mode").unlink()

        (root / "expired-session").touch()
        client.command("send", "recover this")
        client.thread(0, "lost session", lambda t: not t["busy"] and t["fresh_required"])
        (root / "expired-session").unlink()
        client.command("fresh")
        fresh = client.thread(0, "recovered", lambda t: not t["busy"] and t["history"][-1]["text"] == "Reply to recover this")
        assert fresh["session"] != first["session"] and original_texts(fresh).count("recover this") == 1

        # Another account needs the user's word before it can be used.
        (root / "claude-account").write_text("other@example.org")
        ends("must wait", "waiting", "other@example.org")
        assert client.last["connected"] and not client.last["claude"]["connected"]
        before = len([e for e in claude_log(root) if e.get("type") == "user"])
        client.command("send", "blocked")
        client.command("reconnect", "Claude")
        claude_ready(client, "other@example.org")
        assert len([e for e in claude_log(root) if e.get("type") == "user"]) == before
        reply(client, "with the new account")

        ends("expired login", "waiting", "claude auth login")
        assert not client.last["claude"]["connected"]
        (root / "claude-account").write_text("ANTHROPIC_API_KEY")
        client.command("reconnect", "Claude")
        client.wait("an API key is another account", lambda w: w["claude"]["offered"] == "API key")
        client.command("reconnect", "Claude")
        claude_ready(client, "API key")
        reply(client, "on a key")
        with sqlite3.connect(root / "bloody/workspace.sqlite") as db:
            assert [row[0] for row in db.execute(
                "SELECT c.account_ref FROM sessions s JOIN connections c ON c.id=s.connection_id"
                " WHERE s.thread_id=1 AND s.current=1 AND c.provider='claude'")] == ["API key"]
        client.command("usage")
        client.wait("no plan limits", lambda w: w["claude"]["usage"]["state"] == "ready" and "bills" in w["claude"]["usage"]["reason"])


def claude_only(root, env):
    (root / "bin/codex").unlink()
    (root / "claude-account").write_text("claude@example.org")
    with Service(root, dict(env, PATH=str(root / "bin"))) as service, service.connect() as client:
        state = claude_ready(client)
        assert state["missing"] and not state["connected"]
        onboard(client)
        use_claude(client, 0, "ApproveForMe")
        reply(client, "hello")
        client.command("usage")
        shown = client.wait("Claude usage", lambda w: w["claude"]["usage"]["state"] == "ready")["claude"]["usage"]
        assert [(l["name"], l["left"], l["minutes"], l["resets_at"]) for l in shown["limits"]] == [
            ("", 74, 300, 2000000000), ("", 40, 10080, 0), ("Large", 0, 10080, 0)]
        (root / "no-usage").touch()
        client.command("usage")
        client.wait("failed usage", lambda w: w["claude"]["usage"]["state"] == "failed" and w["claude"]["connected"])
        (root / "bin/claude").unlink()
        client.command("reconnect", "Claude")
        client.wait("missing Claude", lambda w: w["claude"]["missing"] and "Install" in w["claude"]["connection"])


def permissions(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "FullAccess")
        client.command("side", "Concurrent")
        client.thread(1, "side thread", lambda t: t["permission"] == "FullAccess")
        client.command("new", "Unaffected", role="Parallel")
        configure(client, 2, "ApproveForMe")
        for index, task in enumerate(("wait chief", "wait side")):
            client.command("send", task, index=index)
            client.thread(index, "provisional reply", lambda t: t["busy"] and t["draft"] == "Draft")
        client.command("settings", model=MODELS[1], mode="AskMe")
        transition = client.wait("pending permission reduction", lambda w: w["threads"][0]["pending_settings"])
        assert all(t["permission"] == "FullAccess" for t in transition["threads"][:2])
        assert transition["threads"][2]["permission"] == "ApproveForMe"
        client.command("send", "blocked during transition")
        unaffected = reply(client, "still working", 2)
        assert unaffected["permission"] == "ApproveForMe"

        interrupted = set()
        for _ in range(2):
            task = wait_for("interrupt receipt", lambda: next(
                (name for name in ("wait chief", "wait side")
                 if name not in interrupted and (root / f"interrupt {name}").exists()),
                None,
            ))
            if interrupted:
                client.command("inspect")
                client.wait("one owner turn stopped, permissions still pending", lambda w:
                            w["threads"][0]["pending_settings"]
                            and sum(t["busy"] for t in w["threads"][:2]) == 1)
            (root / f"release {task}").touch()
            interrupted.add(task)
        settled = client.wait("effective permission reduction", lambda w:
                              all(t["permission"] == "AskMe" and not t["busy"]
                                  for t in w["threads"][:2]))
        for thread in settled["threads"][:2]:
            assert not thread["draft"] and not thread["approval"]
            assert thread["state"] == "interrupted"
            assert [(m["text"], m["unfinished"], m["ended"]) for m in thread["history"][-2:]] == [
                ("Draft", True, ""), ("Stopped.", False, "stopped")]
            assert "blocked during transition" not in original_texts(thread)
        acknowledge_fresh(client, 0, settled["threads"][0])

        client.command("send", "hold approval")
        approval = client.thread(0, "command approval", lambda t: bool(t["approval"]))
        assert approval["approval"] != "cmd:reusable"
        client.command("answer", "accept", token="cmd:reusable")
        client.command("settings", model=MODELS[1], mode="ApproveForMe")
        changed = client.thread(0, "reviewer change", lambda t: t["permission"] == "ApproveForMe" and not t["busy"])
        assert changed["approval"] == ""
        client.command("answer", "accept", token=approval["approval"])
        acknowledge_fresh(client, 0, changed)

        client.command("send", "hold approval")
        next_approval = client.thread(0, "new command approval", lambda t: bool(t["approval"]))
        assert next_approval["approval"] != approval["approval"]
        client.command("answer", "accept", token=approval["approval"])
        client.command("answer", "decline", token=next_approval["approval"])
        client.thread(0, "declined approval", lambda t: not t["approval"])
        client.command("stop")
        client.thread(0, "stopped turn", lambda t: t["state"] == "interrupted" and not t["busy"])
        answers = [r["result"]["decision"] for r in requests(root)
                   if r.get("id") == "cmd:reusable" and "result" in r]
        assert answers == ["decline", "decline"]
        turns = [r["params"] for r in requests(root) if r.get("method") == "turn/start"]
        assert [r["sandboxPolicy"]["type"] for r in turns[:2]] == ["dangerFullAccess"] * 2
        assert turns[-2]["approvalsReviewer"] == "user"
        assert turns[-1]["approvalsReviewer"] == "auto_review"


def reconnect(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        initial = reply(client, "initial question")
        original = initial["session"]
        client.command("send", "wait restart")
        client.thread(0, "running before reconnect", lambda t: t["busy"] and t["draft"] == "Draft")
        with service.connect() as reconnected:
            state = reconnected.thread(0, "restored in-flight work", lambda t: t["busy"])
            assert state["session"] == original and state["draft"] == "Draft"
            assert original_texts(state).count("wait restart") == 1
    with Service(root, env) as service, service.connect() as client:
        recovered = connected(client)["threads"][0]
        assert original_texts(recovered)[-4:] == ["Reply to initial question", "wait restart", "Draft",
                                                 "Interrupted. Check the last action before trying again."]
        assert recovered["state"] == "interrupted" and not recovered["draft"]
        assert recovered["session"] == original
        client.command("send", "disconnect")
        lost = client.wait("provider loss", lambda w: not w["connected"] and w["threads"][0]["state"] == "interrupted")
        assert lost["models"] == []
        (root / "account").write_text("different@example.org")
        client.command("reconnect")
        client.wait("changed account blocked", lambda w: "reconnect the original account" in w["connection"].lower())
        client.command("send", "must be blocked")
        (root / "account").write_text(ACCOUNT)
        client.command("reconnect")
        restored = connected(client)["threads"][0]
        assert "must be blocked" not in original_texts(restored)

        (root / "expired-session").write_text(original)
        before = len([r for r in requests(root) if r.get("method") == "turn/start"])
        client.command("send", "recover this")
        fault = client.thread(0, "resume failure exposed", lambda t: t["fresh_required"] and not t["busy"])
        assert original_texts(fault).count("recover this") == 1
        assert len([r for r in requests(root) if r.get("method") == "turn/start"]) == before
        client.command("fresh")
        fresh = client.thread(0, "explicit fresh-session result", lambda t:
                              not t["busy"] and t["history"][-1]["text"] == "Reply to recover this")
        assert fresh["session"] and fresh["session"] != original
        assert original_texts(fresh).count("recover this") == 1

        client.command("send", "expired login")
        expired = client.wait("expired login blocked", lambda w:
                              not w["connected"] and not w["threads"][0]["busy"]
                              and "sign in" in w["connection"].lower())
        assert expired["models"] == [] and not expired["threads"][0]["busy"]
        (root / "account").write_text(ACCOUNT)
        client.command("reconnect")
        connected(client)
        assert reply(client, "after reconnect")["session"] == fresh["session"]


def denied_binding(root, env):
    (root / "wrong-reviewer").touch()
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "AskMe")
        client.command("send", "must stay blocked")
        blocked = client.thread(0, "wrong reviewer blocked", lambda t:
                                not t["busy"] and t["history"][-2]["text"] == "must stay blocked")
        assert blocked["history"][-1]["ended"] == "waiting" and blocked["history"][-1]["text"] == blocked["status"]
        assert all(r.get("method") != "turn/start" for r in requests(root))


def legacy_migration(root, env):
    location = root / "bloody"
    location.mkdir()
    database = location / "workspace.sqlite"
    snapshot = {
        "user": "LegacyName", "purpose": "LegacyPurpose", "account": ACCOUNT,
        "threads": [
            {"name": "Bloody", "instructions": "Chief of staff", "permission": "AskMe", "model": "test",
             "session": "legacy-main", "history": [{"mine": False, "text": "Existing chief reply"}]},
            {"name": "Atlas", "instructions": "Specialist", "permission": "FullAccess", "model": "test-alt",
             "session": "legacy-atlas", "history": [{"mine": True, "text": "Existing specialist request"}],
             "busy": True, "status": "Waiting for your approval", "turn": "legacy-turn",
             "approval": "7", "draft": "Provisional reply", "action": "echo simulated"},
            {"name": "Atlas Side", "instructions": "Specialist", "parent": 2, "permission": "FullAccess",
             "model": "test-alt", "session": "legacy-side",
             "history": [{"mine": False, "text": "Existing side reply"}]},
        ],
    }
    with sqlite3.connect(database) as db:
        db.execute("CREATE TABLE workspace(id INTEGER PRIMARY KEY, data TEXT NOT NULL)")
        db.execute("INSERT INTO workspace VALUES (1, ?)", (json.dumps(snapshot),))

    for _ in range(2):
        with Service(root, env) as service, service.connect() as client:
            state = connected(client)
            chief, atlas, side = state["threads"]
            assert state["onboarding"] == 2
            assert [t["session"] for t in (chief, atlas, side)] == ["legacy-main", "legacy-atlas", "legacy-side"]
            assert chief["memory"][0]["text"] == "Preferred name: LegacyName"
            assert chief["memory"][1]["text"] == "Workspace purpose: LegacyPurpose"
            assert atlas["memory"] == []
            assert atlas["state"] == "interrupted" and not atlas["busy"]
            assert not atlas["draft"] and not atlas["approval"]
            assert side["parent"] == 2
            assert original_texts(chief) == ["Existing chief reply"]
            assert original_texts(atlas) == ["Existing specialist request", "Provisional reply",
                                             "Interrupted. Check the last action before trying again."]
            assert original_texts(side) == ["Existing side reply"]
        with sqlite3.connect(database) as db:
            assert db.execute("PRAGMA user_version").fetchone()[0] == SCHEMA_VERSION
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
            assert db.execute("SELECT COUNT(*) FROM bots").fetchone()[0] == 2
            assert db.execute("SELECT COUNT(*) FROM threads").fetchone()[0] == 3
            assert db.execute("SELECT COUNT(*) FROM messages").fetchone()[0] == 5
            assert db.execute("SELECT COUNT(*) FROM memories").fetchone()[0] == 2
            assert db.execute("SELECT id,bot_id,parent_id FROM threads ORDER BY id").fetchall() == [
                (1, 1, None), (2, 2, None), (3, 2, 2),
            ]


def invalid_migration(root, env):
    location = root / "bloody"
    location.mkdir()
    database = location / "workspace.sqlite"
    snapshot = json.dumps({"threads": [
        {"name": "Bloody", "instructions": "Chief of staff"},
        {"name": "Orphan", "instructions": "Specialist", "parent": 3},
    ]})
    with sqlite3.connect(database) as db:
        db.execute("CREATE TABLE workspace(id INTEGER PRIMARY KEY, data TEXT NOT NULL)")
        db.execute("INSERT INTO workspace VALUES (1, ?)", (snapshot,))
    with Service(root, env, quiet=True) as service:
        assert service.process.wait(5) != 0
    with sqlite3.connect(database) as db:
        assert db.execute("PRAGMA user_version").fetchone()[0] == 0
        assert db.execute("SELECT data FROM workspace").fetchone()[0] == snapshot


def ended_work(root, env):
    def endings(thread):
        return [(m["ended"], m["text"]) for m in thread["history"] if m["ended"]]

    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        reply(client, "first")

        client.command("send", "fail task")
        failed = client.thread(0, "failed work", lambda t: t["state"] == "failed")
        request, partial, line = failed["history"][-3:]
        assert request["text"] == "fail task" and partial["text"] == "Draft" and partial["unfinished"]
        assert line["ended"] == "failed" and line["text"] == failed["status"] == "Failed. The source is offline."
        reply(client, "what happened")
        told = json.loads(turn_inputs(root)[-1])["conversation"]
        assert [m["from"] for m in told] == ["user", "you, unfinished", "status"]
        reply(client, "carry on")
        assert turn_inputs(root)[-1].count("offline") == 0, "The bot is told again after it has replied"

        for text, line in (("hold normal", "Stopped."),
                           ("build slowly", "Stopped. Check the last action before trying again.")):
            client.command("send", text)
            client.thread(0, "work to stop", lambda t: t["busy"] and t["draft"] == "Draft"
                          and (text == "hold normal" or [s["kind"] for s in t["work"][-1]["steps"][-1:]] == ["Command"]))
            client.command("stop")
            stopped = client.thread(0, "stopped work", lambda t: not t["busy"] and t["state"] == "interrupted")
            assert endings(stopped)[-1] == ("stopped", line)

        client.command("send", "hold normal")
        client.thread(0, "work to lose", lambda t: t["busy"] and t["draft"] == "Draft")
    for _ in range(2):
        with Service(root, env) as service, service.connect() as client:
            connected(client)
            assert [state for state, _ in endings(client.last["threads"][0])] == [
                "failed", "stopped", "stopped", "interrupted"]


def unsent_drafts(root, env):
    with Service(root, env) as service, service.connect() as client:
        connected(client)
        onboard(client)
        configure(client, 0, "ApproveForMe")
        client.command("new", "Atlas", role="Atlas role")
        client.command("draft", "half a thought\n", index=0)
        client.command("draft", "for Atlas", index=1)
        client.thread(1, "a saved draft", lambda t: t["unsent"] == "for Atlas")
        assert not turn_inputs(root), "A draft reached the provider"
    with Service(root, env) as service, service.connect() as client:
        state = connected(client)
        assert [t["unsent"] for t in state["threads"]] == ["half a thought\n", "for Atlas"]
        sent = reply(client, "half a thought")
        assert not sent["unsent"] and client.last["threads"][1]["unsent"] == "for Atlas"
        assert "for Atlas" not in "".join(turn_inputs(root))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "app-server" and os.environ.get("BLOODY_FAKE_CODEX"):
        provider(Path(os.environ["BLOODY_FAKE_CODEX"]))
    else:
        exercises = (pasted_server_commands, managed_servers, isolation, bot_threads, conclusions, report_recovery, stopped_report, unfinished_report, ended_work, unsent_drafts, late_requests, streamed_text, delegation, delegated_stop, version_one, notifications, schedules, clock_and_sleep, portraits, new_bot_preferences, tool_views, usage, claude_turns, claude_team, claude_troubles, claude_only, permissions, reconnect, denied_binding, legacy_migration, invalid_migration)

        def attempt(exercise):
            with tempfile.TemporaryDirectory(prefix="bloody-") as folder:
                root = Path(folder)
                exercise(root, fake_env(root))
            print(f"{exercise.__name__} passed", flush=True)

        # Each has its own service and data, so a few can run at once.
        with ThreadPoolExecutor(4) as pool:
            chosen = [e for e in exercises if not sys.argv[1:] or e.__name__ in sys.argv[1:]]
            for outcome in [pool.submit(attempt, exercise) for exercise in chosen]:
                outcome.result()
