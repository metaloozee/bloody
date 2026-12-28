import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time


def provider():
    import sys

    def emit(**fields):
        print(json.dumps(fields), flush=True)

    def event(method, **fields):
        emit(method=method, params=dict(threadId="s1", **fields))

    for line in sys.stdin:
        req = json.loads(line)
        method = req.get("method")
        params = req.get("params", {})
        if method == "initialized":
            continue
        if method == "initialize":
            result = {}
        elif method == "account/read":
            result = {"account": {"type": "chatgpt", "email": "test@example.org"}}
        elif method == "model/list":
            result = {"data": [{"id": "test"}]}
        elif method in ("thread/start", "thread/resume"):
            assert params["approvalsReviewer"] == "auto_review"
            assert params["sandbox"] == "read-only"
            assert "outcome" in params["developerInstructions"]
            if method == "thread/resume":
                assert params["threadId"] == "s1"
            result = {"thread": {"id": "s1"}}
        elif method == "turn/start":
            assert params["sandboxPolicy"]["type"] == "workspaceWrite"
            emit(id=req["id"], result={"turn": {"id": "t"}})
            text = params["input"][0]["text"]
            if text == "disconnect":
                return
            event("item/started", item={"type": "agentMessage", "phase": "commentary"})
            event("item/agentMessage/delta", delta="Checking")
            event("item/completed", item={"type": "agentMessage", "text": "Checking", "phase": "commentary"})
            event("item/started", item={"type": "agentMessage", "phase": "final_answer"})
            event("item/agentMessage/delta", delta="Draft")
            if text == "stop":
                continue
            emit(id=77, method="item/commandExecution/requestApproval",
                 params={"threadId": "s1", "turnId": "t", "command": "example"})
            continue
        elif method == "turn/interrupt":
            event("turn/completed", turn={"id": "t", "status": "interrupted"})
            continue
        else:
            assert req == {"id": 77, "result": {"decision": "decline"}}
            event("item/completed", item={"type": "agentMessage", "text": "Nothing sent."})
            event("turn/completed", turn={"id": "t", "status": "completed"})
            continue
        emit(id=req["id"], result=result)


def exercise(root, resume):
    env = dict(os.environ, PATH=str(root), XDG_DATA_HOME=str(root))
    with subprocess.Popen(["build/bloodyd"], env=env) as daemon, socket.socket(socket.AF_UNIX) as client:
        try:
            client.settimeout(5)
            for _ in range(100):
                try:
                    client.connect(str(root / "bloody/service.sock"))
                    break
                except (FileNotFoundError, ConnectionRefusedError):
                    time.sleep(0.02)
            stream = client.makefile()

            def wait(predicate):
                for line in stream:
                    data = json.loads(line)
                    if predicate(data):
                        return data["threads"]
                raise AssertionError("daemon stopped")

            def command(op, text="", **kwargs):
                client.sendall((json.dumps(dict(op=op, text=text, **kwargs)) + "\n").encode())

            threads = wait(lambda w: w["models"] == ["test"])
            if resume:
                assert threads[0]["session"] == "s1"
                assert threads[0]["history"][-1]["text"] == "Nothing sent."
                assert threads[2]["parent"] == 1
                command("send", "stop")
                wait(lambda w: w["threads"][0]["draft"] == "Draft")
                command("stop")
                wait(lambda w: "Interrupted" in w["threads"][0]["status"])
                command("send", "disconnect")
                threads = wait(lambda w: "disconnected" in w["connection"])
                assert not threads[0]["busy"] and "Interrupted" in threads[0]["status"]
                command("reconnect")
                wait(lambda w: w["models"] == ["test"])
            else:
                command("send", "Ayan")
                command("send", "Reviews")
                command("settings", model="test", mode="ApproveForMe")
                command("new", "Atlas", role="Research")
                command("side", "Launch")
                command("send", 'Check "launch"')
                threads = wait(lambda w: w["threads"][0]["approval"] == "77")
                assert threads[0]["draft"] == "Draft"
                assert threads[0]["activity"] == "Checking"
                assert all(m["text"] != "Checking" for m in threads[0]["history"])
                assert not threads[1]["history"] and threads[2]["model"] == "test"
                command("answer", "accept", token="stale")
                command("answer", "decline", token="77")
                wait(lambda w: w["threads"][0]["history"][-1]["text"] == "Nothing sent.")
        finally:
            daemon.terminate()


if __name__ == "__main__":
    if Path(__file__).name == "codex":
        provider()
    else:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            mock = root / "codex"
            mock.write_text("#!/usr/bin/python3\n" + Path(__file__).read_text())
            mock.chmod(0o700)
            exercise(root, False)
            exercise(root, True)
            print("Local provider and restart checks passed")
