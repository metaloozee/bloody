# ADR 0002 · Bots report on ended threads

**Status.** Accepted by the product owner, December 2026. Builds on [ADR 0001](0001-conversation-first-interface.md) and completes U6 in the [PRD](../../PRD.md).

## Context

A side thread’s first reply waited for the user’s next message, and a failed or interrupted thread never reached its bot. The user had to notice that work had ended and ask about it.

## Decision

1. **A bot reports without being asked.** When a thread it started completes, fails or is interrupted, the bot gets a turn of its own and posts the conclusion or the blocker in the parent conversation.
2. **Outcomes are combined when they can be.** A busy bot finishes its turn first, then reports on everything that ended meanwhile in one turn. A user message that starts a turn takes the waiting outcomes with it.
3. **The user’s own actions stay quiet.** Stopping a thread or changing settings doesn’t start a report. The bot learns about it with the user’s next message. Follow-up exchanges in a thread that has already answered its task aren’t reported either.
4. **One message starts a limited amount of work.** A bot can start eight threads after each user message, because every report could otherwise start more. Reports are not retried when the provider refuses them.

## Consequences

- Each report spends one model turn from the user’s allowance.
- The composer can’t send while a bot reports. A draft stays in place.
- A report that hits the allowance limit shows the blocker in the conversation. The user’s next message continues from there.
- A report that the service or provider cut off is given again, which spends another turn. One the user stopped is not.
- After a restart, a report waits until the bot’s provider is connected. If the bot needs a fresh session, it waits for the user to confirm one.

## Alternatives considered

- **Copy the thread’s reply into the parent.** No extra turn, but nobody checks, combines or shortens the result.
- **Wait for the user’s next message.** Free, but the user has to come back and ask.
