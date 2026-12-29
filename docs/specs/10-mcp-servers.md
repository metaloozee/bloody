# 10 · Local MCP servers

Open a bot’s **Settings → MCP servers**. Choose **Add server**, paste a local stdio launch command (for example `npx -y @modelcontextprotocol/server-filesystem /home/me/projects`), and optionally name it. Quotes group arguments; the command is parsed without running a shell, so variables, pipes and substitutions do not execute. Choose **Review command** to see the absolute executable resolved on the service’s PATH and the parsed arguments, then **Confirm & save**. A rejected command or name stays in the editor with an inline explanation. The definition is saved disabled and shared across bots. Existing command-plus-arguments clients still work. [ADR 0008](../adr/0008-provider-managed-mcp.md)

## Test and enable

Choose the saved server to review its command, arguments and assignments. **Test** uses the bot’s selected provider to discover tools in a disposable session. The result appears in the server list. Testing sends no prompt. **Enable** gives the bot access, including its schedules and side threads. Work delegated between bots gets the servers enabled for every bot in the chain.

Only test or enable programs you trust. The provider can run the executable as your Linux user during discovery, before any tool approval. It can start it more than once. The provider’s own tool rules and the bot’s permission mode apply to calls. Servers you configured independently in a CLI may also be available. Disable a managed server for all bots before editing or removing it.

## Sessions

Changing an assignment stops affected work through the same settings flow as a model change. A conversation with an existing provider session needs confirmation to start fresh. Messages stay in Bloody. A provider must report every assigned server connected before it receives the prompt. Discovery has a 15-second deadline. If it fails, test the command, update the CLI or disable the server, then confirm a fresh session to retry a held message.

- Codex receives a dotted `mcp_servers.<key>` configuration override per server at thread start or resume. The daemon checks `mcpServerStatus/list` with the thread ID before each turn and unsubscribes retired managed sessions.
- Claude Code receives `--await-initialize` and the `mcpServers` map over stdin on every configured turn. The daemon checks `mcp_servers_applied` and polls `mcp_status` while pending. Only Bloody’s built-in server receives the internal automatic allow rule.

The reference versions are Codex CLI 0.180.0 and Claude Code 2.1.358. Older CLIs that lack these status or initialization fields can block configured turns.

## Local data

The daemon stores up to 32 definitions, their bot assignments and a shared revision in the existing SQLite workspace extra fields. Thread records keep the ordered keys associated with their provider sessions. A definition gets a fresh random key when saved. The daemon rejects stale revisions. Existing workspaces start with an empty registry.

Commands and arguments are plain text in the workspace and desktop connection. Leave out passwords and tokens. The editor supports local stdio and limits each encoded definition to 16 KiB. Remote HTTP, custom environment variables and sign-in are future work.
