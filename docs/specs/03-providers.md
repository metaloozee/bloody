# 03 · Providers

A bot runs on Codex or on Claude. Choosing its model chooses its provider. Bots from before there was a choice stay on Codex. Bloody works with either program alone, and a problem with one leaves the other’s bots working.

## Codex

Bloody launches the installed Codex app server over stdio, binds to the verified ChatGPT account and workspace and lists available models. Requests use the OpenAI model provider and standard service tier. Use `codex login` to sign in, then choose **Reconnect** in Settings. An existing Bloody workspace requires the original ChatGPT account and workspace. Codex manages authentication, subscription usage and tool access.

## Claude

Bloody runs the `claude` program it finds on its PATH, with the account the user signed in to there. It doesn’t offer a sign-in, read credentials or bundle a copy. An account set up with an API key works too. [ADR 0004](../adr/0004-claude-code.md)

- **One process for each turn.** It speaks Claude Code’s `stream-json` format over stdin and stdout. The service checks the account before it sends the message, and the permission mode, model and session before it accepts work. The process ends with the turn, so nothing goes on in the background.
- **One account.** Bloody keeps the first account it sees. If Claude Code is later signed in to another one, or switches between a subscription and an API key, bots wait until the user chooses **Reconnect**.
- **What a bot can use.** Claude Code’s tools for commands, files, search, the web and skills, and the MCP servers in the user’s own Claude settings. Bloody leaves out its tools for subagents, plans, questions and schedules, because Bloody has its own. Bloody’s tools reach Claude as an MCP server that the service answers itself.
- **The user’s settings apply.** Rules in `~/.claude/settings.json` that allow or deny a command hold here too. Settings inside a project folder don’t. Claude Code’s own memory is off, because every bot in the shared folder would read it.

Reconnecting Claude checks the account and models and leaves its work running.

## MCP servers

Both providers can also use the MCP servers the user adds in Bloody, local or remote. The provider connects to them and calls their tools. A call that needs approval shows the server’s name and the tool, whichever provider asks. Codex sends that request as an `mcpServer/elicitation/request` marked `mcp_tool_call`. Bloody declines any other elicitation, because it can’t show the form. [MCP servers](10-mcp-servers.md)

## Permissions

| Mode | Codex | Claude |
| --- | --- | --- |
| Ask me | Workspace-write sandbox with network disabled by default. The user reviews requests for escalation. | `default` mode. The user reviews commands, edits and web pages that Claude Code asks about. It runs commands that only read without asking. |
| Approve for me | Same sandbox. Codex reviews eligible requests and forwards decisions that need the user. Default for new bots. | `auto` mode. Claude Code reviews each action. Some accounts and models lack it, and the bot then says so and waits. |
| Full access | Broad filesystem and network access from Codex. Select it explicitly in Settings. | `bypassPermissions` mode. |

Claude Code runs without a sandbox in every mode, so review is what holds a bot back.

The bot and its own side threads use the same model and permissions. Work for another bot uses the working bot’s model and the narrowest permissions in the chain of bots that asked for it. The service requests the selected model and execution permissions for every dispatched turn. Confirming a settings change during active work suspends dispatch in every conversation that depends on the bot and requests interruption. The effective choice updates once the affected work has stopped. Conversations with a provider session then require confirmation to start fresh.

Bloody can display command, network, file-change, temporary permission and simple approve-or-deny tool requests. Each displayed decision is scoped to the current turn. For Claude it covers exactly the action shown. When Claude asks about several actions at once, they appear one after another. Requests that Bloody cannot safely present are denied or rejected by the service.

## Side threads

Bloody gives each bot’s main session one tool of its own, `start_thread`, through the app server’s experimental `dynamicTools` field, or for Claude through its MCP server. It takes a title and a self-contained task. The service opens a side thread with the bot’s own model and permissions, adds its card to the conversation and starts the task. Up to four threads can be running under one conversation when it asks for another, and eight can start in a main conversation and everything below it after each user message.

A thread owes its bot an outcome until it completes a reply. When it completes, fails or is interrupted, the service queues the outcome and starts a turn in the parent thread as soon as that thread is idle and its provider is available. The turn’s input carries the outcomes in `sideThreadResults`, an empty `userMessage` and an `event` that says the user wrote nothing new. A thread the user stopped is queued without starting a turn. [ADR 0002](../adr/0002-bots-report-back.md)

## Work between bots

Every session also has `list_bots`, which returns the number, name and role of each bot that could take part of the work, and `ask_bot`, which takes a bot’s number, a title, a request and the context to share. The service opens a thread for the other bot under the asking conversation. That bot’s first turn receives `requestFrom`, `request` and `sharedContext`. It doesn’t receive saved memory. The service refuses a bot that is already in the chain, has no available model or is waiting for a change to its settings. [ADR 0003](../adr/0003-bots-ask-each-other.md)

A thread that is waiting for others holds its own outcome until they have ended and it has answered. A bot that asked and then waits keeps showing **Waiting for** and the other bot’s name.

## Sessions and recovery

A thread keeps its local history across provider sessions. Changing the provider, model or permission mode starts a new one. For Codex, the service opens or resumes sessions in read-only mode and verifies the returned session and settings. Later turns reuse the verified session within the same app-server process. A session keeps the tools it was created with, so Bloody opens a new one when its tools have changed since. The first turn of any new session carries the latest messages of the conversation, up to 16 KiB, in `conversation`. Reconnecting or rechecking the account clears the verification cache.

Use **Stop work** to interrupt an active request. If the stop remains unconfirmed, **Reconnect** in Settings can restart Codex and interrupt its remaining work. A Claude process that hasn’t stopped after five seconds is ended. A partial reply remains provisional until the provider confirms the turn completed. If the turn ends any other way, the partial reply stays in the conversation, marked unfinished, above a line with the outcome and reason. The bot’s next turn receives both in `conversation`, together with the request. [ADR 0005](../adr/0005-ended-work-leaves-a-line.md) The latest state distinguishes running, waiting, completed, interrupted and failed work. Review any uncertain side effects before retrying interrupted work.

Reopening the desktop reconnects to the running service with current progress and decisions. If the service or provider stops, unfinished work becomes interrupted. A report that was cut off this way is given again once the provider is connected. The next request can resume the stored session. If a session fails to resume, confirming **Continue with a fresh session** retries the pending message in new provider context. Earlier messages stay available in Bloody.

If the provider reports expired authorization, an unavailable model or exhausted usage, Bloody keeps the request in the conversation and shows the blocker. Restoring access, selecting an available model or waiting for usage to reset lets you try again.

## Usage

Opening **Usage** reads `account/rateLimits/read` from the app server, then again each minute while it stays open. For Claude it asks Claude Code with `get_usage`, which sends no message to a model. Bloody shows the remaining share of every window each provider reports, its reset time and any credit balance. An account that pays for what it uses has no windows, and the sheet says so. A disconnected or changed account clears the report.
