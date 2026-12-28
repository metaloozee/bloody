# Bloody

Bloody is a native Linux messenger for local bots. It uses the ChatGPT subscription signed into Codex CLI. Model requests draw on that account’s allowance.

## Run

```sh
codex login status
make install
```

Then open **Bloody** from the application menu. Opening it again brings the open window forward. `./build/bloody` runs a build without installing it.

1. Answer the chief’s two introductory questions. They cover what to call you, what you do and what you want the chief to take care of.
2. Select **Choose model** and review the bot’s model and permission mode. New bots start with **Approve for me**. [Permission modes](docs/specs/03-providers.md#permissions)
3. Press Enter to send a task or Shift+Enter for a new line. Use **New bot** for a specialist with its own portrait, instructions and preferences. Click the portrait there or in the bot’s settings to choose another. When a request splits into separate work, the bot starts a thread and shows it as a card in the conversation. Click the card to open the thread beside it. When the thread ends, the bot posts the conclusion, or what stopped the work, in the conversation where you asked. A bot can also ask another bot for help. The card then shows that bot’s portrait, and the thread shows what was asked, what was shared and what came back. **Usage** in the sidebar shows how much of your Codex allowance is left and when it resets. **Share result** copies the side thread’s latest completed reply into the main conversation.
4. Use the settings button at the top of a conversation, then **Memory**, to add or forget the selected bot’s preferences. [Saved memory](docs/specs/07-memory.md)
5. Ask a bot to do something every day or on certain weekdays at a set time. Open the schedule’s card to see its runs, pause it or stop it. [Schedules](docs/specs/06-schedules.md)
6. Close the window to leave active work running, then reopen Bloody to reconnect to the background service. A desktop notification tells you when a bot finishes, fails or needs a decision, and opens the right conversation. [Notifications](docs/specs/05-notifications.md) One desktop connection is active at a time.
7. Click a file card to preview what a bot wrote. The terminal button beside a bot’s activity shows the commands it ran and their output. [Views](docs/specs/09-views.md)
8. Switch between light, dark and your system’s setting at the bottom of the sidebar.

## Build and verify

Use the pinned Blood toolchain alongside Codex CLI, Clang, Make, Python 3 and the GTK 3, GLib, SQLite and json-c development packages. On Ubuntu the packages are `clang make python3 pkg-config libgtk-3-dev libsqlite3-dev libjson-c-dev`. Use SQLite 3.38 or newer with JSON support, and a Linux display or WSLg to open the desktop. [Blood toolchain](https://github.com/anomalyco/blood#readme)

- `make check` builds both programs, runs Blood tests, checks and lints the workspace, then exercises the daemon with a simulated Codex CLI in a temporary directory.
- After `make build`, run `python3 tests/live_codex.py --run` to verify two streamed replies and session resumption across a service restart. This sends two synthetic prompts from a temporary workspace using your signed-in ChatGPT subscription.
- `python3 tests/live_codex.py --run --threads` checks side threads the same way. The model starts two threads, one is interrupted by a service restart, and the bot has to report on both by itself. It takes about six model turns and prints the bot’s conclusions and your remaining usage.
- `python3 tests/live_codex.py --run --bots` has one bot ask another and report the answer, in about three model turns.
- `make install` puts both binaries in `~/.local/bin`, adds Bloody to the application menu and starts the background service at login, so schedules run before you open the window. Both keep the PATH of the shell that ran `make install`, so run it from one where `codex` works.
- For local headers outside the system paths, set `CFLAGS`, `GTK_LIBS` and `SYS_LIBS` in the optional untracked `build/local.mk`.

## Local data

The service uses a SQLite database at `$XDG_DATA_HOME/bloody/workspace.sqlite`, defaulting to `~/.local/share/bloody/workspace.sqlite`. It contains conversations, bot profiles, saved memory, the end of recent command output, account identifiers and provider session references in plain text. Codex manages credentials and its own session files. All bots share the sibling `work/` directory as their Codex working directory.

If upgrading from the original Linux preview, stop the old background service before opening the new desktop. [Upgrade steps](docs/specs/04-persistence.md#upgrade-from-the-preview)

## Specifications

This milestone covers one Codex account with specialists the user creates and side threads that bots start, including work they hand to each other. Live browser views and additional providers remain future work.

- Product scope, vocabulary and target contracts. [PRD](PRD.md), [glossary](GLOSSARY.md), [domain model](docs/specs/01-domain.md)
- Layout and visual scale. [Interface](docs/specs/08-interface.md), [ADR 0001](docs/adr/0001-conversation-first-interface.md), [ADR 0002](docs/adr/0002-bots-report-back.md), [ADR 0003](docs/adr/0003-bots-ask-each-other.md)
- Conversation and model behavior. [Response guide](docs/specs/02-responses.md), [Codex provider](docs/specs/03-providers.md), [notifications](docs/specs/05-notifications.md), [schedules](docs/specs/06-schedules.md), [views](docs/specs/09-views.md)
- Local data and context. [Workspace persistence](docs/specs/04-persistence.md), [saved memory](docs/specs/07-memory.md)
