# ADR 0005 · Work that ends without a reply leaves a line

**Status.** Accepted by the product owner, December 2026. Covers U5, U9 and U12 in the [PRD](../../PRD.md). Builds on [ADR 0002](0002-bots-report-back.md).

## Context

When a turn failed, was interrupted or was refused by its provider, the reason showed below the conversation only until the next message replaced it. Whatever the bot had already written was thrown away. Afterwards the conversation held a request with no answer and no explanation. The user couldn’t tell failed work from work that never started, and a bot in a new session didn’t know that its last attempt had stopped partway.

## Decision

1. **One line for each turn that ends without a confirmed reply.** It stays in the conversation, after the request, and gives the outcome and the reason.
2. **A partial reply stays above its line.** The line says that it is unfinished. Progress notes stay out, as they do for finished work.
3. **Stopping is not a failure.** Work the user stopped, directly or by changing settings, leaves **Stopped.** It adds the advice to check the last action only when the bot had started one.
4. **The line is the state.** While a line is the latest thing in a conversation, the same reason isn’t repeated below it. Buttons for recovering still appear there.
5. **The bot is told.** After a line, its next turn receives everything since its latest finished reply: the request, any partial reply and the line. The last two are labeled for what they are, so a bot can’t take a partial reply for something it finished.
6. **A line is never a reply.** It can’t be shared, delivered to another bot, shown as a card’s latest reply or counted as the answer a thread owes. Neither can a partial reply.

Two cases have not ended, so they leave no line. A report that was cut off and will be given again is one. A request that waits for the user to confirm a fresh session is the other.

## Consequences

- A conversation that hits a limit several times shows one line for each attempt.
- A partial reply can be wrong or stop mid-sentence. It was already on screen while it streamed.
- Several places take the last message in a thread to be the reply or the request: delivering an outcome, sharing a result, retrying, building a turn’s input, notifications and thread cards. `is_reply` in `pkg/bots/conversation.blood` decides what counts as one.
- The database needs no upgrade. Conversations from before this change don’t gain lines for past failures.

## Alternatives considered

- **Show failures only in Activity.** The conversation stays cleaner, but the user has to go looking for the reason a request has no answer. Activity also doesn’t exist for a bot that has run nothing.
- **Keep the reason below the conversation until the user dismisses it.** Only the latest failure would survive, and it needs a control of its own.
- **Let the bot explain the failure in its own words.** That costs a turn, and the provider that would write it is often what failed.
