# ADR 0003 · Bots ask each other

**Status.** Proposed, December 2026. Covers U7 and U8 in the [PRD](../../PRD.md). Builds on [ADR 0002](0002-bots-report-back.md).

## Context

A bot could only split work into its own side threads. The user had to carry messages between specialists. The draft domain model described goals, runs and assignments as separate records.

## Decision

1. **An assignment is a thread.** A bot asks another through `ask_bot`. The service opens a thread under the asking conversation where the other bot works. Its first messages are the request and the shared context, word for word. The thread already records who asked, who works, the state and the outcome, so there is no separate assignment record.
2. **The answer comes back the way a side thread’s does.** A bot that asked others owes its own answer only after theirs have come back.
3. **The narrowest access in the chain applies.** Delegated work runs with full access only when every bot in the chain has it. It asks the user when any bot in the chain is set to **Ask me**. A settings change on one of them stops the work that depends on it.
4. **Memory never travels.** The receiving bot works without private memory, its own included, because its reply goes to another bot. It gets its role, the request and the shared context.
5. **No circles, and one shared limit.** A bot already in the chain can’t be asked again. The limit of eight threads after each user message covers the whole tree below a main conversation. Four can run under one thread at a time.
6. **Portraits identify speakers.** A thread between bots shows each bot’s portrait beside its words. A thread opened from another thread has a back button.

## Consequences

- One hand-off takes three model turns: the request, the answer and the conclusion. If the other bot asks a third, it takes five.
- A bot can’t use what it remembers about the user in work for another bot. The asking bot has to include it.
- The user can write in a delegated thread. Doing so before the bot has answered doesn’t cancel the answer it owes.
- Stopping a delegated thread stops the work below it. The asking bot learns about it with the user’s next message. If the asking bot owes an answer itself, it answers with what it has.

## Alternatives considered

- **Goal, run and assignment tables.** Nothing reads them yet. Recurring goals will need their own records for schedules and occurrences.
- **Deliver requests into the other bot’s main conversation.** The bot would answer with its private context in view, and the user’s conversation would fill with work they didn’t ask for there.
- **Let the receiving bot use its memory and trust its instructions to keep it private.** That can’t be enforced.
