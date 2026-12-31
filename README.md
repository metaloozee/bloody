# Bloody

Bloody is a native Linux messenger for local bots. Bots run on the programs you already have: Codex CLI with a ChatGPT subscription, Claude Code with the account signed in to it, or both. Model requests draw on that account’s allowance.

## Run

Sign in to at least one of them with `codex login` or `claude auth login`. Then:

```sh
make install
```

Then open **Bloody** from the application menu. Opening it again brings the open window forward. `./build/bloody` runs a build without installing it.

1. Answer the chief’s two introductory questions. They cover what to call you, what you do and what you want the chief to take care of.
2. Select **Choose model** and review the bot’s model and permission mode. The model also decides whether the bot runs on Codex or Claude, and bots on either can ask each other for help. New bots start with **Approve for me**. [Permission modes](docs/specs/03-providers.md#permissions)
3. Press Enter to send a task or Shift+Enter for a new line. Use **New bot** for a specialist with its own portrait, instructions and preferences. Click the portrait there or in the bot’s settings to choose another. When a request splits into separate work, the bot starts a thread and shows it as a card in the conversation. Click the card to open the thread beside it. When the thread ends, the bot posts the conclusion, or what stopped the work, in the conversation where you asked. A bot can also ask another bot for help. The card then shows that bot’s portrait, and the thread shows what was asked, what was shared and what came back. **Usage** in the sidebar shows how much of each allowance is left and when it resets. **Share result** copies the side thread’s latest completed reply into the main conversation.
4. Use the settings button at the top of a conversation, then **Memory**, to add or forget the selected bot’s preferences. [Saved memory](docs/specs/07-memory.md)
5. Ask a bot to do something every day or on certain weekdays at a set time. Open the schedule’s card to see its runs, pause it or stop it. [Schedules](docs/specs/06-schedules.md)
6. Close the window to leave active work running, then reopen Bloody to reconnect to the background service. A desktop notification tells you when a bot finishes, fails or needs a decision, and opens the right conversation. [Notifications](docs/specs/05-notifications.md) One desktop connection is active at a time.
7. Click a file card to preview what a bot wrote. The terminal icon in the header shows the commands the bot ran, their output and what was approved. [Views](docs/specs/09-views.md)
8. Choose light, dark or your system’s setting under **Appearance** in the sidebar.
9. Open **Tools** in the sidebar to give your bots MCP servers. Add one yourself, or take one Bloody found in your Claude or Codex settings. Every bot can use it until you turn it off for one. [MCP servers](docs/specs/10-mcp-servers.md)

## Build and verify

Use the pinned Blood toolchain alongside Codex CLI or Claude Code, Clang 19 or newer, Make and the development packages for GLib, SQLite, json-c and Blood’s UI toolkit. On Ubuntu, besides Clang, the packages are `make pkg-config curl unzip libglib2.0-dev libsqlite3-dev libjson-c-dev libwayland-dev libxkbcommon-dev libxcb1-dev libxcb-randr0-dev libfreetype-dev libharfbuzz-dev libfontconfig-dev libdbus-1-dev`. The first build downloads a pinned [wgpu-native](https://github.com/gfx-rs/wgpu-native) for x86-64 or ARM64 into `build/` and checks it. Use SQLite 3.38 or newer with JSON support. To open the desktop you need a Linux display or WSLg and a Vulkan driver, such as `mesa-vulkan-drivers`. [Blood toolchain](https://github.com/anomalyco/blood#readme)

On WSL, Ubuntu’s Mesa can’t reach the GPU, so the processor draws the window, slowly and without animations. Mesa’s `dzn` driver fixes that. The third-party [kisak-mesa](https://launchpad.net/~kisak/+archive/ubuntu/kisak-mesa) PPA has it, and replaces Mesa for the whole system:

```sh
sudo add-apt-repository ppa:kisak/kisak-mesa && sudo apt upgrade
```

`dzn` isn’t a certified Vulkan driver, and with it the window takes 2–3 seconds to open.

- `make check` builds both programs, runs the tests, then checks and lints the workspace. The tests in `tests/` run the built daemon with stand-ins for Codex CLI and Claude Code, each in a temporary directory. After `make build/bloodyd build/stand-in build/notifications`, `blood test tests -k TEXT` runs only the ones whose name has that text.
- After `make build build/stand-in`, run `blood run e2e.live.main -- codex --run` to verify two streamed replies and session resumption across a service restart. This sends two synthetic prompts from a temporary workspace using your signed-in ChatGPT subscription.
- `blood run e2e.live.main -- codex --run --threads` checks side threads the same way. The model starts two threads, one is interrupted by a service restart, and the bot has to report on both by itself. It takes about six model turns and prints the bot’s conclusions and your remaining usage.
- `blood run e2e.live.main -- codex --run --bots` has one bot ask another and report the answer, in about three model turns.
- `blood run e2e.live.main -- claude --run` checks the same with your signed-in Claude Code: a resumed session, a declined file, one bot asking another and your usage. It takes about six model turns. Its sessions stay in Claude Code’s own history.
- `make install` puts both binaries in `~/.local/bin` and the graphics library in `~/.local/lib/bloody`, adds Bloody to the application menu and starts the background service at login, so schedules run before you open the window. Both keep the PATH of the shell that ran `make install`, so run it from one where `codex` and `claude` work.
- For local headers outside the system paths, set `CFLAGS` and `SYS_LIBS` in the optional untracked `build/local.mk`.

## Local data

The service uses a SQLite database at `$XDG_DATA_HOME/bloody/workspace.sqlite`, defaulting to `~/.local/share/bloody/workspace.sqlite`. It contains conversations, bot profiles, saved memory, the end of recent command output, account identifiers and provider session references in plain text. Secret values for MCP servers are in `mcp-secrets.json` beside it, also in plain text and readable only by your Linux user. Codex and Claude Code manage credentials and their own session files. All bots share the sibling `work/` directory as their working directory.

If upgrading from the original Linux preview, stop the old background service before opening the new desktop. [Upgrade steps](docs/specs/04-persistence.md#upgrade-from-the-preview)

## Specifications

This milestone covers one Codex account and one Claude account, with specialists the user creates and side threads that bots start, including work they hand to each other. Live browser views and other providers remain future work.

- Product scope, vocabulary and target contracts. [PRD](PRD.md), [glossary](GLOSSARY.md), [domain model](docs/specs/01-domain.md)
- Layout and visual scale. [Interface](docs/specs/08-interface.md), [ADR 0001](docs/adr/0001-conversation-first-interface.md), [ADR 0002](docs/adr/0002-bots-report-back.md), [ADR 0003](docs/adr/0003-bots-ask-each-other.md), [ADR 0004](docs/adr/0004-claude-code.md), [ADR 0005](docs/adr/0005-ended-work-leaves-a-line.md), [ADR 0006](docs/adr/0006-native-blood-interface.md), [ADR 0007](docs/adr/0007-replies-can-be-drawn.md)
- Conversation and model behavior. [Response guide](docs/specs/02-responses.md), [providers](docs/specs/03-providers.md), [notifications](docs/specs/05-notifications.md), [schedules](docs/specs/06-schedules.md), [views](docs/specs/09-views.md)
- Local data and context. [Workspace persistence](docs/specs/04-persistence.md), [saved memory](docs/specs/07-memory.md)
