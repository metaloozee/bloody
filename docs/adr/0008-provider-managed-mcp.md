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

1. **Bloody owns configuration and assignment.** Store shared definitions in the daemon’s workspace. Require explicit opt-in per bot. Intersect grants across delegated work. Treat a changed effective set as a session change.
2. **Delegate MCP client operations to the installed CLI.** Supply overrides on Codex thread binding and Claude stream initialization. Preserve Codex dynamicTools and Claude’s SDK-hosted bloody server for internal actions. Keep provider configuration files under user control.
3. **Use native stdio and Streamable HTTP.** Normalize a pasted command, URL or single JSON definition into the same reviewed record. Supply an HTTP URL directly to Codex and an HTTP entry with an explicit type to Claude.
4. **Delegate optional browser sign-in to mcp-remote.** Launch the installed bridge as a stdio server with HTTP-only transport. Pass the browser environment and a cache directory unique to the definition. This avoids global CLI registration and lets both providers and assigned bots use the same account. The bridge owns callback handling, token storage and refresh. A new definition key starts with an empty cache. Disabling or deleting a definition leaves the old cache and upstream grant in place.
5. **Preserve provider permission behavior.** External tools receive no automatic Bloody allow rule. Explain local execution and remote contact at enablement. A provider may start a server during discovery before a model asks to use it.

## Consequences

Only browser sign-in needs Node.js and mcp-remote, which opens a temporary callback listener. Provider updates can change control messages, status semantics or tool visibility. Each adapter needs independent compatibility tests. A per-turn Claude process can repeat startup costs and a shared Codex process needs verified thread cleanup. An assignment controls the configuration Bloody supplies. It cannot constrain every tool independently available to the user’s CLI.

Direct resource browsing, uniform per-call enforcement, centrally managed sign-in or sharing a connection across providers would justify revisiting a daemon-owned MCP client or gateway.

## Alternatives considered

- **Edit each provider’s global settings.** This affects unrelated CLI sessions, creates conflicting sources of truth and complicates per-bot removal.
- **Proxy every server through Bloody’s bot tools.** This requires transport supervision, discovery, schema translation, cancellation, result conversion and a new approval boundary. It also risks extending the trusted internal allow rule to third-party actions.
- **Adopt T3’s gateway immediately.** This supports credential isolation and centralized revocation, at the cost of an authenticated endpoint, session binding, destination validation and token lifecycle management. Reconsider when Bloody owns connector credentials.
