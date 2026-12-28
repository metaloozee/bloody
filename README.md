# Bloody

Bloody is a native messenger for local bots. This Linux preview uses the ChatGPT account signed into Codex CLI. Sending a task consumes that account’s allowance.

## Run

```sh
codex login status
make build
./build/bloody
```

1. Answer the chief’s two introductory questions. These answers stay local until the chief receives a model-backed request.
2. Select **Choose model**, choose a Codex model and review the permission setting. **Approve for me** asks Codex to review eligible requests. **Full access** can run commands outside the workspace without sandbox protection.
3. Send a task. Use **New Bot** for a specialist with separate instructions and model selection. Use **＋ Thread** for an independent side conversation with the same bot. **Share result** copies its latest completed reply into the main conversation.
4. Close the window to leave active work running. Launch Bloody again to reconnect. Only one desktop connection is active at a time.

## Build and verify

Use [Blood](https://github.com/anomalyco/blood#readme) with the pinned toolchain, Clang, Make, Python 3 and the GTK 3, GLib, SQLite and json-c development packages. On Ubuntu the packages are `clang make python3 pkg-config libgtk-3-dev libsqlite3-dev libjson-c-dev`. A Linux display or WSLg is required to open the window.

- `make check` builds both programs, runs Blood tests, checks and lints the workspace, then exercises the daemon with a simulated Codex CLI in a temporary directory.
- `make install` puts both binaries in `~/.local/bin`. Run `bloody` from a shell where `codex` is on PATH.
- For local headers outside the system paths, set `CFLAGS`, `GTK_LIBS` and `SYS_LIBS` in the optional untracked `build/local.mk`.

## Local data and boundaries

The service stores one SQLite snapshot at `$XDG_DATA_HOME/bloody/workspace.sqlite`, defaulting to `~/.local/share/bloody/workspace.sqlite`. This includes chats, profile information, account email and session references in plain text. Codex manages credentials and its own session files. The working directory for Codex is the sibling `work/` directory. All bots share this directory. Separate conversations do not isolate filesystem access.

The GTK desktop connects to the background service through a local Unix socket. Blood handles the conversation model, presentation, permissions and Codex protocol. C bridges GTK, operating system calls and SQLite. The service starts Codex on demand at startup. To stop the service, finish or interrupt active work, close the window and terminate the corresponding `bloodyd` process.

## Scope

The [PRD](PRD.md) defines the product. Consult the [glossary](GLOSSARY.md) for domain terms, the [domain specification](docs/specs/01-domain.md) for target records and contracts, and the [response guide](docs/specs/02-responses.md) for how bots should communicate.

This preview supports one Codex account, manual side threads and command approvals. Unsupported approval requests return an error. Settings changes require idle conversations. There is no automatic delegation, scheduler, live browser, desktop notification delivery or alternate provider yet. The current snapshot has a 16 MiB limit. It does not implement the full domain schema.
