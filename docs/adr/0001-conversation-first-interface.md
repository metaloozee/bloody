# ADR 0001 · Conversation-first interface

**Status.** Accepted by the product owner, December 2026. Updates the conversation interface and U6 in the [PRD](../../PRD.md).

## Context

The first interface listed side threads in the sidebar and asked the user to create them. It relied on taglines and helper text to explain itself, and it used stock GTK dialogs, menus and icons. People had to manage the work instead of asking for it.

## Decision

1. **The user talks to a bot, and the bot organizes the work.** The bot decides when to start a side thread. The desktop has no control for creating one.
2. **A side thread appears where it started.** Its card sits in the parent conversation and shows the thread’s title and latest state. Selecting the card opens the thread in the right pane.
3. **The sidebar holds bots, New bot and Usage.** Threads never appear there. A bot’s row carries the working indicator and unread count of its threads.
4. **Short tasks open as sheets inside the window.** Settings, memory, usage and confirmations share one sheet style. Operating system dialogs are not used.
5. **The layout has to explain itself.** Add text only for content, state, choices or consequences. Taglines, helper text and secondary labels are a sign that the layout needs work.
6. **One small scale covers everything.** [Interface specification](../specs/08-interface.md) sets the spacing, type, radius and five color tokens. Gradients are not used.

## Consequences

- Starting a thread depends on the model choosing the `start_thread` tool, which uses an experimental Codex field. A bot whose session predates the tool needs a fresh session. [Codex provider](../specs/03-providers.md#side-threads)
- A thread’s result has to reach the bot that started it. [ADR 0002](0002-bots-report-back.md) decides how the bot reports it.
- Side threads from earlier versions have no recorded starting point, so their cards appear at the top of the parent conversation.
- Usage describes Codex, the only provider. Adding another provider means choosing which one the sheet shows.

## Alternatives considered

- **Threads nested under each bot in the sidebar.** Built and rejected. It separated the thread from the request that caused it and gave the user a second list to manage.
- **Usage shown permanently in the sidebar.** Rejected because it adds a number to every screen and needs constant polling for something checked occasionally.
- **Untitled UI icons.** Its license does not allow redistribution in this repository. Phosphor is MIT licensed.
