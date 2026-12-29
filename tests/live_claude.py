"""Checks Bloody against the installed, signed-in Claude Code. This uses the account's allowance."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import sys
import tempfile

sys.dont_write_bytecode = True
from smoke import Service, fake_env


CODE = "orbit-finch-374"
FIRST = f"Remember this code for my next message: {CODE}. Use no tools. Reply only: Ready."
WRITE = "Use the Write tool once to create a file named kite.txt in the working directory with the text: kite"
ASK = ("Kestrel knows the kite code. Use list_bots, then ask_bot with the title Kite code to get it. "
       "When the answer arrives, tell me the code.")


def discover(client):
    state = client.wait("Claude Code to answer", lambda w: w["claude"]["connected"] or
                        not w["claude"]["connection"].endswith("…") and w["claude"]["connection"], timeout=30)
    assert state["claude"]["connected"], state["claude"]["connection"]
    return state


def turn(client, text):
    client.command("send", text)
    client.thread(0, "the turn to start", lambda t: t["busy"], timeout=10)
    done = client.thread(0, "the turn to end", lambda t: not t["busy"] or t["approval"], timeout=120)
    assert done["approval"] or done["state"] == "completed", done["status"]
    return done


def run(root, binary, requested):
    env = fake_env(root)
    # Codex stays a stand-in. Only Claude Code is real.
    (root / "bin/claude").write_text(f"#!/bin/sh\nexec {shlex.quote(binary)} \"$@\"\n")
    with Service(root, env, quiet=True) as service, service.connect() as client:
        models = [m["id"] for m in discover(client)["claude"]["models"]]
        model = requested or next((m for m in models if m in ("haiku", "sonnet")), models[0])
        assert model in models, f"Choose one of these models: {', '.join(models)}"
        client.command("send", "Test user")
        client.command("send", "Text-only verification")
        client.command("new", "Kestrel", role=f"Keeper of the kite code. The kite code is {CODE}.")
        client.wait("a second bot", lambda w: len(w["threads"]) == 2)
        for index in (0, 1):
            client.command("settings", index=index, model=model, mode="AskMe", provider="Claude")
            client.thread(index, "its settings", lambda t: t["model"] == model and t["permission"] == "AskMe")
        session = turn(client, FIRST)["session"]
        waiting = turn(client, WRITE)
        assert waiting["approval"] and "kite.txt" in waiting["action"], "Claude wrote without asking"
        client.command("answer", "decline", token=waiting["approval"])
        client.thread(0, "the declined turn", lambda t: not t["busy"], timeout=120)
        assert not list(root.rglob("kite.txt")), "A declined file was written"
    with Service(root, env, quiet=True) as service, service.connect() as client:
        discover(client)
        client.command("remember", "Never repeat this phrase: copper lantern", always=True)
        turn(client, "Which file did I just decline? Use no tools. Reply with its name only.")
        assert client.last["threads"][0]["session"] == session, "A replacement session was used"
        client.command("send", ASK)
        state = client.wait("the other bot's answer", lambda w: len(w["threads"]) == 3 and
                            w["threads"][2]["report"] == "Settled" and not w["threads"][0]["busy"], timeout=180)
        assert CODE in state["threads"][0]["history"][-1]["text"], "The conclusion left out the finding"
        assert "copper lantern" not in str(state["threads"][2]["history"]), "Private memory was shared"
        client.command("usage")
        usage = client.wait("a usage report", lambda w: w["claude"]["usage"]["state"], timeout=30)["claude"]["usage"]
        for limit in usage["limits"]:
            print(f"Usage: {limit['name'] or 'Claude'}, {limit['minutes']} minute window, {limit['left']}% left")
        if usage["reason"]:
            print(f"Usage: {usage['reason']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="Use the current Claude sign-in and its allowance")
    parser.add_argument("--model", help="Choose an available Claude model")
    args = parser.parse_args()
    if not args.run:
        parser.error("--run is required to use the Claude account")
    binary = shutil.which("claude")
    if not binary:
        parser.error("Claude Code must be installed and signed in")
    with tempfile.TemporaryDirectory(prefix="bloody-live-") as folder:
        try:
            run(Path(folder), os.path.abspath(binary), args.model)
        except AssertionError as failure:
            parser.exit(1, f"{failure}\n")
    print("Real Claude resumed its session, waited for approval and asked another bot.")


if __name__ == "__main__":
    main()
