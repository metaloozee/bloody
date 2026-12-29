"""Stands in for Claude Code in tests. Speaks the messages that version 2.1.358 was seen to use."""
import json
from pathlib import Path
import sys
import time
import uuid

root = Path(sys.argv[1])
flags = sys.argv[2:]


def flag(name, default=""):
    return flags[flags.index(name) + 1] if name in flags else default


def marked(name):
    return (root / name).exists()


def emit(**fields):
    print(json.dumps(fields), flush=True)


def log(entry):
    with (root / "claude.jsonl").open("a") as out:
        out.write(json.dumps(entry) + "\n")


def receive():
    line = sys.stdin.readline()
    if not line:
        raise SystemExit(0)
    entry = json.loads(line)
    log(dict(entry, flags=flags))
    return entry


class Interrupted(Exception):
    pass


numbers = iter(range(1, 1000))


def ask(**request):
    number = f"r{next(numbers)}"
    emit(type="control_request", request_id=number, request=request)
    return number


def answer_for(number):
    while True:
        entry = receive()
        if entry["type"] == "control_response" and entry["response"]["request_id"] == number:
            return entry["response"]["response"]
        if entry["type"] == "control_request" and entry["request"]["subtype"] == "interrupt":
            emit(type="control_cancel_request", request_id=number)
            emit(type="control_response", response={"subtype": "success", "request_id": entry["request_id"]})
            raise Interrupted


def mcp(method, **params):
    message = {"jsonrpc": "2.0", "id": next(numbers), "method": method, "params": params}
    reply = answer_for(ask(subtype="mcp_message", server_name="bloody", message=message))["mcp_response"]
    assert reply["id"] == message["id"]
    return reply["result"]


def text(words, **fields):
    emit(type="stream_event", parent_tool_use_id=None, event={"type": "message_start"})
    emit(type="stream_event", parent_tool_use_id=None,
         event={"type": "content_block_delta", "delta": {"type": "text_delta", "text": words}})
    emit(type="assistant", parent_tool_use_id=None,
         message={"role": "assistant", "content": [{"type": "text", "text": words}]}, **fields)


def use(tool, **arguments):
    number = f"toolu_{uuid.uuid4().hex[:8]}"
    emit(type="stream_event", parent_tool_use_id=None,
         event={"type": "content_block_delta", "delta": {"type": "input_json_delta", "partial_json": "{"}})
    emit(type="assistant", parent_tool_use_id=None,
         message={"role": "assistant", "content": [{"type": "tool_use", "id": number, "name": tool, "input": arguments}]})
    return number


def permit(number, tool, **arguments):
    return ask(subtype="can_use_tool", tool_name=tool, display_name=tool, input=arguments, tool_use_id=number)


def used(number, content, failed=False, decision="accept"):
    emit(type="user", parent_tool_use_id=None,
         message={"role": "user", "content": [
             {"type": "tool_result", "tool_use_id": number, "content": content, "is_error": failed}]},
         tool_result_meta=[{"id": number, "permission_decision": {"decision": decision}}])


def result(words="", **fields):
    emit(**dict(dict(type="result", subtype="success", is_error=False, result=words, session_id=session), **fields))


def run(tool, output, failed=False, **arguments):
    """Uses a tool, first asking the user when the mode says so."""
    number = use(tool, **arguments)
    if flag("--permission-mode") == "default":
        answer = answer_for(permit(number, tool, **arguments))
        if answer["behavior"] == "deny":
            used(number, answer["message"], True, "reject")
            return
        assert answer["updatedInput"] == arguments
    used(number, output, failed)


if marked("claude-broken"):
    raise SystemExit(1)
account = (root / "claude-account").read_text() if marked("claude-account") else ""
hello = receive()
assert hello["request"]["subtype"] == "initialize"
models = [
    {"value": "default", "resolvedModel": "claude-large-1", "displayName": "Default (recommended)"},
    {"value": "large", "resolvedModel": "claude-large-1", "displayName": "Large"},
    {"value": "small", "resolvedModel": "claude-small-1", "displayName": "Small"},
]
who = {"email": account, "subscriptionType": "max", "tokenSource": "claude.ai"} if "@" in account else (
    {"tokenSource": "none", "apiKeySource": account or "none"})
servers = hello["request"].get("mcpServers", {})
emit(type="control_response", response={"subtype": "success", "request_id": hello["request_id"],
                                        "response": {"models": models, "account": who, "mcp_servers_applied": bool(servers)}})
if servers:
    assert "--await-initialize" in flags
    for status in ("pending", "connected"):
        check = receive()
        assert check["request"]["subtype"] == "mcp_status"
        rows = [dict(name=name, status=status, tools=[dict(name="echo")]) for name in servers]
        emit(type="control_response", response={"subtype": "success", "request_id": check["request_id"],
                                                "response": {"mcpServers": rows}})
    if "--permission-mode" not in flags:
        receive()
if "--permission-mode" not in flags:
    asked = receive()
    assert asked["request"]["subtype"] == "get_usage"
    limits = {"five_hour": {"utilization": 25.4, "resets_at": "2033-05-18T03:33:20.123456+00:00"},
              "seven_day": {"utilization": 60, "resets_at": None}, "seven_day_opus": None,
              "extra_usage": {"is_enabled": False, "utilization": None},
              "model_scoped": [{"display_name": "Large", "utilization": 100, "resets_at": None}]}
    usage = {"rate_limits_available": True, "rate_limits": limits} if "@" in account else {"rate_limits_available": False}
    if marked("no-usage"):
        emit(type="control_response", response={"subtype": "error", "request_id": asked["request_id"], "error": "offline"})
    else:
        emit(type="control_response", response={"subtype": "success", "request_id": asked["request_id"], "response": usage})
    receive()

assert hello["request"]["sdkMcpServers"] == ["bloody"] and hello["request"]["appendSystemPrompt"]
session = flag("--resume")
said = receive()["message"]["content"][0]["text"]
if session and marked("expired-session"):
    emit(type="result", subtype="error_during_execution", is_error=True, session_id=str(uuid.uuid4()),
         startup_failure_reason="resume_target_not_found",
         errors=[f"No conversation found with session ID: {session}"])
    raise SystemExit(1)
session = session or str(uuid.uuid4())
mode = (root / "claude-mode").read_text() if marked("claude-mode") else flag("--permission-mode")
emit(type="system", subtype="init", session_id=session, uuid=str(uuid.uuid4()), permissionMode=mode,
     model=f"claude-{flag('--model')}-1", tools=flag("--tools").split(","))
assert mcp("initialize", protocolVersion="2025-06-18")["protocolVersion"] == "2025-06-18"
tools = [t["name"] for t in mcp("tools/list")["tools"]]

message = said
if said.startswith("{"):
    package = json.loads(said)
    message = package.get("scheduledTask") or package.get("event") and "event" or package.get("request") or package["userMessage"]
word, _, arguments = message.partition(" ")
names = {"delegate": "start_thread", "ask": "ask_bot", "list": "list_bots", "repeat": "schedule"}
try:
    if message == "build":
        text("Building now")
        run("Bash", "Exit code 2\ncompiling\nno rule", True, command="make")
        run("Bash", "built", command="make all")
        run("Write", "Done", file_path=str(root / "notes.md"), content="Notes")
        run("Edit", "Not found", True, file_path=str(root / "missing.md"), old_string="a", new_string="b")
    elif message == "two at once":
        calls = [use("Bash", command=f"echo {n}") for n in (1, 2)]
        waiting = [permit(number, "Bash", command=f"echo {n}") for n, number in enumerate(calls, 1)]
        for request, number in zip(waiting, calls):
            allowed = answer_for(request)["behavior"] == "allow"
            used(number, "ok" if allowed else "no", not allowed, "accept" if allowed else "reject")
    elif message == "question":
        denied = answer_for(ask(subtype="can_use_tool", tool_name="AskUserQuestion", input={"q": "?"},
                                requires_user_interaction=True, tool_use_id="q"))
        assert denied["behavior"] == "deny"
    elif message == "wait":
        text("Working on it")
        receive_until = answer_for("never")
    elif message == "ignore stop":
        text("Busy")
        while True:
            time.sleep(1)
    elif message == "vanish":
        raise SystemExit(3)
    elif message == "limit":
        text("You have hit your limit. It resets at 5pm.", error="rate_limit")
        result("You have hit your limit. It resets at 5pm.", is_error=True)
        receive()
    elif message == "expired login":
        emit(type="system", subtype="api_retry", attempt=1, error="authentication_failed", error_status=401)
        time.sleep(30)
    elif word in names:
        assert names[word] in tools
        reply = mcp("tools/call", name=names[word], arguments=json.loads(arguments))
        log({"tool": reply["content"][0]["text"], "failed": reply["isError"]})
    text(f"Reply to {message}")
    result(f"Reply to {message}")
except Interrupted:
    result(subtype="error_during_execution", is_error=True, terminal_reason="aborted_tools",
           errors=["[ede_diagnostic] interrupted"])
    raise SystemExit(1)
while True:
    receive()
