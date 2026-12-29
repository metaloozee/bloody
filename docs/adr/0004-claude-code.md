# ADR 0004 · Bots can run on the user’s Claude Code

**Status.** Accepted, December 2026. Covers U2, U3 and U12 in the [PRD](../../PRD.md).

## Context

Codex was assumed throughout the service, the stored workspace and the Usage sheet. The user wants bots on Claude as well, on the subscription they already have. There were two ways to do it: bundle Anthropic’s Agent SDK, or run the Claude Code program the user has installed. T3 Code does the second through the SDK.

## Decision

1. **Run the installed `claude`.** The SDK is a Node package that starts this same program and speaks JSON lines with it. Bloody speaks those lines directly, so it needs no Node runtime. The SDK’s published types describe them.
2. **The user signs in to Claude Code, never to Bloody.** Bloody doesn’t offer a login, read credentials or send requests to Anthropic itself.
3. **Keep to one account.** A changed account or a switch to an API key changes who pays, so it waits for the user.
4. **One process for each turn.** Codex serves every thread from one process. A Claude process holds one conversation. Starting one takes a fraction of a second, and ending it with the turn leaves nothing running.
5. **Choosing a model chooses the provider.** There is no separate provider setting to keep in step.
6. **Both providers get the same tools from the service.** That is how a bot on one can ask a bot on the other, with the same limits on access and memory.

## Consequences

- Claude reports a command’s output when the command ends, so the terminal view fills in at once.
- There is no sandbox. **Ask me** relies on Claude Code asking.
- A new Claude Code version can change the messages. The service checks what it depends on and stops the turn when something doesn’t match. It was built against version 2.1.358.
- Anthropic doesn’t let other products offer Claude sign-in or route requests through users’ plans without approval. Bloody runs the user’s own unmodified program on their own computer, which those terms don’t clearly settle. Ask Anthropic before distributing Bloody to others.

## Alternatives considered

- **Bundle the Agent SDK.** It adds Node and a second copy of Claude Code, which would drift from the one the user keeps up to date.
- **Call the Claude API.** It needs an API key and leaves tools, permissions and sessions for Bloody to build.
- **Keep one process open for each thread.** It saves the start-up time and leaves idle processes that have to be watched, checked again for a changed account and cleaned up.
