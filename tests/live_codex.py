import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from smoke import Service, install_provider


CODE = "orbit-finch-374"
FIRST_REPLY = "The small orange kite is ready for its first flight."
FIRST_PROMPT = f"Remember this code for my next message: {CODE}. Use no tools. Reply exactly: {FIRST_REPLY}"
THREAD_PROMPT = (
    "Start one side thread titled Kite check. Give it exactly this task: "
    f"Use no tools. Reply exactly: The kite code is {CODE}."
)
LONG_PROMPT = (
    "Start one side thread titled Long count. Give it exactly this task: "
    "Use no tools. Write every whole number from 1 to 2000 in words, one per line."
)
SECOND_PROMPT = "What code did I give you in my previous message? Use no tools. Reply with the code only."

BOT_PROMPT = ("Kestrel knows the kite code. Use list_bots, then ask_bot with the title Kite code to get it. "
              "When the answer arrives, tell me the code.")

def forward_codex(root, binary):
    arguments = [binary, *sys.argv[1:], "--log-dir", str(root / "codex-logs")]
    if "--forced-login-method" not in arguments:
        arguments.extend(["--forced-login-method", "chatgpt"])
    disabled = (
        "apps", "browser_use", "computer_use", "goals", "hooks", "image_generation",
        "js_repl", "memories", "multi_agent", "multi_agent_v2", "plugins", "shell_tool",
        "unified_exec", "view_image",
    )
    for feature in disabled:
        arguments.extend(["--disable", feature])
    arguments.extend(["--enable", "skip_host_skill_discovery"])
    for config in (
        'model_provider="openai"', 'web_search="disabled"', "mcp_servers={}",
        "project_doc_max_bytes=0", "analytics.enabled=false",
        f"sqlite_home={json.dumps(str(root / 'codex-state'))}",
    ):
        arguments.extend(["-c", config])
    with subprocess.Popen(arguments, stdin=sys.stdin.buffer, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL) as codex:
        try:
            for line in codex.stdout:
                message = json.loads(line)
                method = message.get("method", "")
                item = message.get("params", {}).get("item", {}) if method else {}
                allowed = ["userMessage", "agentMessage", "reasoning"]
                threads = os.environ.get("BLOODY_LIVE_THREADS")
                if threads:
                    allowed.append("dynamicToolCall")
                request = method and "id" in message and not (threads and method == "item/tool/call")
                if request or (method in ("item/started", "item/completed") and item.get("type") not in allowed):
                    (root / "tool-activity").touch()
                    return 1
                sys.stdout.buffer.write(line)
                sys.stdout.buffer.flush()
        finally:
            if codex.poll() is None:
                codex.terminate()
        return codex.wait()


def discover(client):
    return client.wait("a ChatGPT Codex connection and model catalog",
                       lambda w: w["connected"] and bool(w["models"]), timeout=20)


def streamed_reply(client, prompt, expected):
    client.command("send", prompt)
    streamed = client.thread(
        0, "a streamed draft",
        lambda t: bool(t["draft"] and t["busy"]) or
        (t["history"] and not t["busy"] and
         (t["history"][-1]["text"] in (prompt, expected))),
        timeout=45,
    )
    assert streamed["busy"] and streamed["draft"], "The service did not expose a streamed draft"
    result = client.thread(0, "a finished turn", lambda t: not t["busy"], timeout=45)
    assert result["state"] == "completed" and result["session"], "The Codex turn did not complete"
    assert result["history"][-1]["text"].strip() == expected, "Unexpected Codex reply"
    return result["session"]


def print_usage(client):
    client.command("usage")
    usage = client.wait("a usage report", lambda w: w["usage"]["state"] in ("ready", "failed"), timeout=20)["usage"]
    assert usage["state"] == "ready", usage["reason"]
    for limit in usage["limits"]:
        print(f"Usage: {limit['name'] or 'Codex'}, {limit['minutes']} minute window, {limit['left']}% left")
    if usage["credits"]:
        print(f"Usage: credits {usage['credits']}")


def conclusion(client, title, state):
    """Wait for the bot's own message about a thread. Nobody writes to it in between."""
    def done(w):
        main, side = w["threads"][0], next((t for t in w["threads"] if t["name"] == title), None)
        return side and side["state"] == state and not main["busy"] and not main["wake"]

    w = client.wait(f"a conclusion about {title}", done, timeout=120)
    main = w["threads"][0]
    assert main["state"] == "completed", main["status"]
    messages = main["history"]
    card = max(i for i, m in enumerate(messages) if m["thread"] and m["text"] == title)
    replies = [m["text"] for m in messages[card + 1:]]
    assert len(replies) == 2, f"Expected an acknowledgment and a conclusion, got {replies}"
    print(f"{title}: {replies[-1]}")
    return replies[-1]


def exercise_text(root, env, prepare):
    with Service(root, env, quiet=True) as service, service.connect() as client:
        prepare(client)
        session = streamed_reply(client, FIRST_PROMPT, FIRST_REPLY)
    with Service(root, env, quiet=True) as service, service.connect() as client:
        restored = discover(client)["threads"][0]
        assert restored["session"] == session, "The provider session was missing after restart"
        assert restored["history"][-1]["text"].strip() == FIRST_REPLY, "The prior reply was missing after restart"
        assert streamed_reply(client, SECOND_PROMPT, CODE) == session, "The follow-up used a replacement session"


def exercise_threads(root, env, prepare):
    with Service(root, env, quiet=True) as service, service.connect() as client:
        prepare(client)
        print_usage(client)
        client.command("send", THREAD_PROMPT)
        assert CODE in conclusion(client, "Kite check", "completed"), "The conclusion left out the finding"
        client.command("send", LONG_PROMPT)
        client.wait("a thread to interrupt", lambda w: not w["threads"][0]["busy"] and
                    any(t["name"] == "Long count" and t["busy"] and t["draft"] for t in w["threads"]), timeout=120)
    with Service(root, env, quiet=True) as service, service.connect() as client:
        discover(client)
        conclusion(client, "Long count", "interrupted")
        print_usage(client)


def exercise_bots(root, env, prepare):
    with Service(root, env, quiet=True) as service, service.connect() as client:
        prepare(client)
        client.command("new", "Kestrel", role="Keeper of the kite code. The kite code is " + CODE + ".")
        kestrel = client.wait("a second bot", lambda w: len(w["threads"]) == 2)["threads"]
        client.command("settings", index=1, model=kestrel[0]["model"], mode="AskMe")
        client.thread(1, "the second bot's settings", lambda t: t["model"] == kestrel[0]["model"])
        client.command("remember", "Never repeat this phrase: copper lantern", always=True)
        client.command("send", BOT_PROMPT)
        assert CODE in conclusion(client, "Kite code", "completed"), "The conclusion left out the finding"
        work = client.last["threads"][-1]
        assert work["owner"] == 2, "Another bot should have done the work"
        assert not any("copper lantern" in m["text"] for m in work["history"]), "Private memory was shared"
        print_usage(client)


def run(root, binary, requested, exercise):
    env = dict(os.environ, BLOODY_LIVE_CODEX=str(root), BLOODY_REAL_CODEX=binary)
    env.pop("BLOODY_LIVE_THREADS", None)
    if exercise is not exercise_text:
        env["BLOODY_LIVE_THREADS"] = "1"
    for variable in ("OPENAI_API_KEY", "CODEX_API_KEY", "OPENAI_BASE_URL"):
        env.pop(variable, None)
    for name in ("codex-logs", "codex-state"):
        (root / name).mkdir()
    # This also puts a signed-out stand-in in place of Claude Code.
    env = install_provider(root, Path(__file__).resolve(), env)

    def prepare(client):
        models = discover(client)["models"]
        model = requested or next((name for name in models if "sol" in name.lower()), models[0])
        assert model in models, "Requested model is absent from the Codex catalog"
        client.command("send", "Test user")
        client.command("send", "Text-only verification")
        client.command("settings", model=model, mode="AskMe")
        client.thread(0, "synthetic profile and Ask me settings",
                      lambda t: t["model"] == model and t["permission"] == "AskMe")

    exercise(root, env, prepare)
    assert not (root / "tool-activity").exists(), "Codex attempted a tool call or requested input"


def main():
    parser = argparse.ArgumentParser(description="Exercise Bloody through the real Codex subscription.")
    parser.add_argument("--run", action="store_true", help="Use the current ChatGPT sign-in and its allowance")
    parser.add_argument("--threads", action="store_true",
                        help="Check side threads and usage in about six turns instead of two text-only turns")
    parser.add_argument("--bots", action="store_true",
                        help="Check one bot asking another in about three turns")
    parser.add_argument("--model", help="Choose an available Codex model")
    args = parser.parse_args()
    if not args.run:
        parser.error("--run is required to exercise the ChatGPT subscription")
    binary = shutil.which("codex")
    if not binary:
        parser.error("Codex must be installed and signed into ChatGPT")
    with tempfile.TemporaryDirectory(prefix="bloody-live-") as folder:
        root = Path(folder)
        try:
            run(root, os.path.abspath(binary), args.model, exercise_bots if args.bots else exercise_threads if args.threads else exercise_text)
        except AssertionError as failure:
            diagnostic = "Codex attempted a tool call or requested input" if (root / "tool-activity").exists() else failure
            parser.exit(1, f"{diagnostic}\n")
    if args.bots:
        print("One bot asked another through real Codex and reported its answer.")
    elif args.threads:
        print("Real Codex started two side threads and reported a finished and an interrupted one by itself.")
    else:
        print("Real Codex streamed two replies and recalled the code after a daemon restart.")


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "app-server" and os.environ.get("BLOODY_LIVE_CODEX"):
        raise SystemExit(forward_codex(Path(os.environ["BLOODY_LIVE_CODEX"]), os.environ["BLOODY_REAL_CODEX"]))
    main()
