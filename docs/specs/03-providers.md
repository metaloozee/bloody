# 03 · Codex provider

Bloody launches the installed Codex app server over stdio, binds to the verified ChatGPT account and workspace and lists available models. Requests use the OpenAI model provider and standard service tier. Use `codex login` to sign in, then choose **Reconnect** in Settings. An existing Bloody workspace requires the original ChatGPT account and workspace. Codex manages authentication, subscription usage and tool access.

## Permissions

| Mode | Codex execution |
| --- | --- |
| Ask me | Workspace-write sandbox with network disabled by default. The user reviews requests for escalation. |
| Approve for me | Same sandbox. Codex reviews eligible requests and forwards decisions that need the user. Default for new bots. |
| Full access | Broad filesystem and network access from Codex. Select it explicitly in Settings. |

The bot and its side threads use the same model and permissions. The service requests the selected model and execution permissions for every dispatched turn. Confirming a settings change during active work suspends dispatch in those conversations and requests interruption. The effective choice updates once the affected work has stopped. Conversations with a provider session then require confirmation to start fresh.

Bloody can display command, network, file-change, temporary permission and simple approve-or-deny tool requests. Each displayed decision is scoped to the current turn. Requests that Bloody cannot safely present are denied or rejected by the service.

## Side threads

Bloody gives each bot’s main session one tool of its own, `start_thread`, through the app server’s experimental `dynamicTools` field. It takes a title and a self-contained task. The service opens a side thread with the bot’s own model and permissions, adds its card to the conversation and starts the task. Up to four side threads per bot can be running when it asks for another, and a bot can start eight after each user message. Sessions created before this tool existed gain it after a fresh session.

A thread owes its bot an outcome until it completes a reply. When it completes, fails or is interrupted, the service queues the outcome and starts a turn in the parent thread as soon as that thread is idle and Codex is available. The turn’s input carries the outcomes in `sideThreadResults`, an empty `userMessage` and an `event` that says the user wrote nothing new. A thread the user stopped is queued without starting a turn. [ADR 0002](../adr/0002-bots-report-back.md)

## Sessions and recovery

A thread keeps its local history across Codex sessions. The service opens or resumes sessions in read-only mode and verifies the returned session and settings. Later turns reuse the verified session within the same app-server process. Reconnecting or rechecking the account clears the verification cache.

Use **Stop work** to interrupt an active request. If the stop remains unconfirmed, **Reconnect** in Settings can restart the provider and interrupt remaining work. A partial reply remains provisional until Codex confirms the turn completed. The latest state distinguishes running, waiting, completed, interrupted and failed work. Review any uncertain side effects before retrying interrupted work.

Reopening the desktop reconnects to the running service with current progress and decisions. If the service or provider stops, unfinished work becomes interrupted. The next request can resume the stored Codex session. If a session fails to resume, confirming **Continue with a fresh session** retries the pending message in new provider context. Earlier messages stay available in Bloody.

If Codex reports expired authorization, an unavailable model or exhausted usage, Bloody keeps the request in the conversation and shows the blocker. Restoring access, selecting an available model or waiting for usage to reset lets you try again.

## Usage

Opening **Usage** reads `account/rateLimits/read` from the app server, then again each minute while it stays open. Bloody shows the remaining share of every window Codex reports, its reset time and any credit balance. A disconnected or changed account clears the report.
