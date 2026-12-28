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
SECOND_PROMPT = "What code did I give you in my previous message? Use no tools. Reply with the code only."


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
                if (method and "id" in message) or (
                    method in ("item/started", "item/completed")
                    and item.get("type") not in ("userMessage", "agentMessage", "reasoning")
                ):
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


def run(root, binary, requested):
    env = dict(os.environ, BLOODY_LIVE_CODEX=str(root), BLOODY_REAL_CODEX=binary)
    for variable in ("OPENAI_API_KEY", "CODEX_API_KEY", "OPENAI_BASE_URL"):
        env.pop(variable, None)
    for name in ("codex-logs", "codex-state"):
        (root / name).mkdir()
    env = install_provider(root, Path(__file__).resolve(), env)
    with Service(root, env, quiet=True) as service, service.connect() as client:
        models = discover(client)["models"]
        model = requested or next((name for name in models if "sol" in name.lower()), models[0])
        assert model in models, "Requested model is absent from the Codex catalog"
        client.command("send", "Test user")
        client.command("send", "Text-only verification")
        client.command("settings", model=model, mode="AskMe")
        client.thread(0, "synthetic profile and Ask me settings",
                      lambda t: t["model"] == model and t["permission"] == "AskMe")
        session = streamed_reply(client, FIRST_PROMPT, FIRST_REPLY)
    with Service(root, env, quiet=True) as service, service.connect() as client:
        restored = discover(client)["threads"][0]
        assert restored["session"] == session, "The provider session was missing after restart"
        assert restored["history"][-1]["text"].strip() == FIRST_REPLY, "The prior reply was missing after restart"
        assert streamed_reply(client, SECOND_PROMPT, CODE) == session, "The follow-up used a replacement session"
    assert not (root / "tool-activity").exists(), "Codex attempted a tool call or requested input"


def main():
    parser = argparse.ArgumentParser(description="Send two text-only turns through the real Codex subscription.")
    parser.add_argument("--run", action="store_true", help="Use the current ChatGPT sign-in and its allowance")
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
            run(root, os.path.abspath(binary), args.model)
        except AssertionError as failure:
            diagnostic = "Codex attempted a tool call or requested input" if (root / "tool-activity").exists() else failure
            parser.exit(1, f"{diagnostic}\n")
    print("Real Codex streamed two replies and recalled the code after a daemon restart.")


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "app-server" and os.environ.get("BLOODY_LIVE_CODEX"):
        raise SystemExit(forward_codex(Path(os.environ["BLOODY_LIVE_CODEX"]), os.environ["BLOODY_REAL_CODEX"]))
    main()
