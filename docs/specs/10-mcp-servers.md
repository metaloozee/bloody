# 10 · MCP servers

**Tools** in the sidebar lists the servers all bots share, each with its state. A bot’s settings open the same list. [ADR 0008](../adr/0008-provider-managed-mcp.md)

## Add a server

**Add server** asks for a command, URL or JSON in one field, then a name and any variables. Text that starts with `https://` or `http://` is a URL, anything else a command. A new server is on for every bot, including on scheduled runs. Open it to turn it off for one.

- **Command** such as `npx -y @modelcontextprotocol/server-filesystem /home/me/projects`. Quotes group arguments. Bloody finds the program on the service’s PATH and passes arguments without a shell. The program runs as your Linux user, possibly more than once and before any tool approval.
- **URL** of a Streamable HTTP server. Plain HTTP works only with localhost, 127.0.0.1 or [::1]. The older SSE transport isn’t supported.
- **JSON** in the form other tools use, such as `{"mcpServers":{"Docs":{"command":"npx","args":["docs-mcp"],"env":{"KEY":"…"}}}}`. Pasting it fills in the form. Only the first server is read.

A command gets environment variables, a URL gets headers. A value can refer to the service’s own environment as `${NAME}` or `${NAME:-default}`. A server whose variable isn’t set doesn’t start and says which one is missing.

## Found in your agents

The list also shows servers in the user’s own Claude settings (`~/.claude.json`, for the user and each project) and Codex settings. **Add** opens the form with the definition filled in. Written-out values are left behind and must be entered again. Bloody never changes those settings. The provider keeps loading its own copy, so its bots see that server twice until it is removed there.

## Secrets

A value marked **Secret** goes to `mcp-secrets.json` in the data directory, in plain text, readable only by the Linux user. The desktop shows only that it is saved. Secrets are not in the workspace database, notifications or activity. The provider receives them when a session opens. Addresses, commands, arguments and other values are plain text in the workspace, so don’t put secrets there.

## Sign-in

A server that answers with a sign-in request shows **Sign in**, in the list and above the composer of a conversation that went without it. It opens the browser and allows 135 seconds. This needs `mcp-remote` on the service’s PATH (`npm install -g mcp-remote`, tested with 0.20.0).

The bridge keeps credentials under `mcp-auth/<account>` in the data directory. All bots and both providers use that account. It survives an edit that leaves the address unchanged. **Sign out**, a new address or removing the server deletes them here. Access given at the remote service must be revoked there.

## Checks

After a server is saved, the service opens a disposable session with Codex, or Claude if Codex isn’t connected, and reads the server’s status and tool count. It sends no prompt. **Check again** repeats this. Every turn also updates the state.

## Sessions

A change applies to the next message, without confirmation. Codex can’t change a session’s servers, so the bot gets a new session with its recent messages. Claude keeps its session. Work passed between bots gets the servers that are on for every bot in the chain.

A turn waits up to 15 seconds for its servers, then starts with those that connected. The thread records the missing ones. If the provider hasn’t opened the session by then, the turn fails and needs a fresh session.

- Codex receives a dotted `mcp_servers.<key>` configuration override per server at thread start or resume. The daemon checks `mcpServerStatus/list` with the thread ID before each turn and unsubscribes retired sessions.
- Claude Code receives `--await-initialize` and the `mcpServers` map over stdin on every turn with servers. The daemon checks `mcp_servers_applied` and polls `mcp_status` while pending. Only Bloody’s built-in server receives the internal automatic allow rule.

The reference versions are Codex CLI 0.180.0 and Claude Code 2.1.358. Older CLIs that lack these fields can block turns with servers.

## Local data

The workspace holds up to 32 definitions of up to 16 KiB, with the bots each is off for and its last known state. Threads keep the keys their session was opened with. Saving gives a server a new key, so an old session can’t refer to a changed definition. Definitions from before servers were on by default stay off for the bots that had them off.
