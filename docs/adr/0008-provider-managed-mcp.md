# ADR 0008 · Let the installed providers connect to user MCP servers

**Status.** Accepted, December 2026. [Specification 10](../specs/10-mcp-servers.md)

## Context

Bloody runs a shared Codex app server and one Claude Code process per turn. The user wants to configure external tools once and use them across providers. Today each CLI can bring its own settings. Bloody also supplies bot-specific tools with different transport mechanisms. [Provider contract](https://github.com/metaloozee/bloody/blob/66fb5eda5006e1d34e7ff7700f8fd4f55c6071c2/docs/specs/03-providers.md) · [ADR 0004](https://github.com/metaloozee/bloody/blob/66fb5eda5006e1d34e7ff7700f8fd4f55c6071c2/docs/adr/0004-claude-code.md)

## What T3 Code does

At revision aeb0d6d, T3 resolves settings and thread overrides before handing a tool set to its adapters. Its import path reads existing provider settings without writing them. [Resolution](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/mcp/resolveAgentTools.ts) · [Import](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/mcp/AgentMcpServers.ts)

- **Codex.** T3 registers its own authenticated HTTP endpoint under two names with different tool filters. User servers get individual dotted mcp_servers keys. It skips incompatible transport merges with existing definitions. [Adapter](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/orchestration-v2/Adapters/CodexAdapter.ts#L1988-L2145)
- **Claude.** T3 combines its own HTTP endpoint with user servers in the Agent SDK’s mcpServers map. It scopes automatic allowances to its own tools. Its launch code also handles routed stdio and checks the initialization response. [Options](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/orchestration-v2/Adapters/ClaudeAdapter.ts#L3448-L3478) · [Launch](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/orchestration-v2/Adapters/ClaudeAdapter.ts#L2186-L2345)
- **Gateway.** For HTTP servers T3 signs in to, the provider receives a session credential and a T3 route. T3 adds the upstream credential on the final hop. This gives T3 a place to enforce access and manage sign-in. [Gateway](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/mcp/McpGateway.ts) · [Policy](https://github.com/pingdotgg/t3code/blob/aeb0d6df6cba49907edc7dab83446dcfb1b85174/apps/server/src/mcp/mcpGatewayPolicy.ts)

## Decision

1. **Bloody owns configuration and access.** Store shared definitions in the daemon’s workspace. A new server is on for every bot, and the user can turn it off for one. Work passed between bots gets only what every bot in the chain may use.
2. **Delegate MCP client operations to the installed CLI.** Supply overrides on Codex thread binding and Claude stream initialization. Preserve Codex dynamicTools and Claude’s SDK-hosted bloody server for internal actions. Keep provider configuration files under user control.
3. **Use native stdio and Streamable HTTP.** Normalize a command, URL or JSON definition into the same record. Supply an HTTP URL directly to Codex and an HTTP entry with an explicit type to Claude.
4. **Keep secrets apart.** Hold secret values in an owner-only file that only the daemon reads. The desktop, the workspace and the activity log see names. Hand values to the provider in the session’s configuration, never as arguments.
5. **Delegate browser sign-in to mcp-remote.** Launch the installed bridge as a stdio server with HTTP-only transport, a cache directory per server and the browser environment, which providers can filter out. Both providers and all bots share the account. The bridge owns callback handling, token storage and refresh.
6. **A broken server doesn’t block work.** Start the turn with what connected within 15 seconds and show what is missing. A server without its sign-in stays out until it has one.
7. **Preserve provider permission behavior.** External tools receive no automatic Bloody allow rule. The form says that every bot gets the server, including on scheduled runs. A provider may start a server before a model asks to use it.

## Change from the first version

The first version saved a server disabled and asked the user to review, test and enable it for each bot, confirming a fresh session each time. It held every message until all servers connected. That was the safer default, but it took too many steps to add one tool, and one broken server stopped a bot. Decisions 1 and 6 replace it. The cost is that a new server reaches bots that run unattended, so the form says so. Servers from the first version stay off for the bots that had them off.

## Consequences

Only browser sign-in needs Node.js and mcp-remote, which opens a temporary callback listener. Provider updates can change control messages, status semantics or tool visibility. Each adapter needs independent compatibility tests. A per-turn Claude process can repeat startup costs and a shared Codex process needs verified thread cleanup. Turning a server off controls the configuration Bloody supplies. It cannot constrain every tool independently available to the user’s CLI, and a server added in both places reaches that provider’s bots twice.

Direct resource browsing, uniform per-call enforcement, centrally managed sign-in or sharing a connection across providers would justify revisiting a daemon-owned MCP client or gateway.

## Alternatives considered

- **Edit each provider’s global settings.** This affects unrelated CLI sessions, creates conflicting sources of truth and complicates per-bot removal.
- **Proxy every server through Bloody’s bot tools.** This requires transport supervision, discovery, schema translation, cancellation, result conversion and a new approval boundary. It also risks extending the trusted internal allow rule to third-party actions.
- **Adopt T3’s gateway immediately.** This supports credential isolation and centralized revocation, at the cost of an authenticated endpoint, session binding, destination validation and token lifecycle management. Reconsider when Bloody owns connector credentials.
