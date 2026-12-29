# 10 · MCP servers

Open a bot’s **Settings → MCP servers → Add server**. Paste one of the following and optionally supply a name. [ADR 0008](../adr/0008-provider-managed-mcp.md)

- **Local command** such as `npx -y @modelcontextprotocol/server-filesystem /home/me/projects`. Quotes group arguments. Bloody resolves the executable on the service PATH and passes arguments without shell expansion.
- **Streamable HTTP URL** such as `https://example.com/mcp`. Plain HTTP works only with localhost, 127.0.0.1 or [::1]. Omit user credentials, query strings and fragments.
- **One JSON definition** such as `{"command":"echo","args":["hello world"]}` or `{"mcpServers":{"Docs":{"type":"http","url":"https://example.com/mcp"}}}`. A single entry under `servers` also works. The map key supplies the default name. The optional type must match the transport (`stdio` or `http`). The importer rejects extra fields including headers and environment variables.

Review the resolved executable and arguments or the endpoint and sign-in method. Choose **Confirm & save** to create a shared, disabled definition. A rejected command or name stays in the editor. Existing command-plus-arguments clients still work.

## Browser sign-in

For OAuth, install Node.js and make `mcp-remote` available on the service PATH (tested with `npm install -g mcp-remote@0.20.0`). Switch on **Browser sign-in (OAuth)** before review. Save, then **Test** and complete sign-in in the browser before enabling. Test allows 135 seconds for this flow. Regular turns still have a 15-second deadline.

The bridge stores credentials under `$XDG_DATA_HOME/bloody/mcp-auth/<server-key>` (default `~/.local/share/bloody/mcp-auth/<server-key>`). Both providers and all bots using that definition share the account. Create separate definitions for different accounts. Editing creates a new key and can require signing in again. To disconnect permanently, disable the server for all bots, revoke access at the remote service and remove its cache directory. Removing the definition alone leaves those credentials in place.

## Test and enable

Choose the saved server to review its connection and assignments. **Test** uses the bot’s selected provider to discover tools in a disposable session. The result appears in the server list. Testing sends no prompt. **Enable** gives the bot access, including its schedules and side threads. Work delegated between bots gets the servers enabled for every bot in the chain.

Only test or enable trusted servers. Discovery can contact a remote service or open a browser. The provider can run the executable as your Linux user during discovery, before any tool approval. It can start it more than once. The provider’s own tool rules and the bot’s permission mode apply to calls. Servers you configured independently in a CLI may also be available. Disable a managed server for all bots before editing or removing it.

## Sessions

Changing an assignment stops affected work through the same settings flow as a model change. A conversation with an existing provider session needs confirmation to start fresh. Messages stay in Bloody. A provider must report every assigned server connected before it receives the prompt. Discovery has a 15-second deadline. If it fails, test the command, update the CLI or disable the server, then confirm a fresh session to retry a held message.

- Codex receives a dotted `mcp_servers.<key>` configuration override per server at thread start or resume. The daemon checks `mcpServerStatus/list` with the thread ID before each turn and unsubscribes retired managed sessions.
- Claude Code receives `--await-initialize` and the `mcpServers` map over stdin on every configured turn. The daemon checks `mcp_servers_applied` and polls `mcp_status` while pending. Only Bloody’s built-in server receives the internal automatic allow rule.

The reference versions are Codex CLI 0.180.0 and Claude Code 2.1.358. Older CLIs that lack these status or initialization fields can block configured turns.

## Local data

The daemon stores up to 32 definitions, their bot assignments and a shared revision in the existing SQLite workspace extra fields. Thread records keep the ordered keys associated with their provider sessions. A definition gets a fresh random key when saved. The daemon rejects stale revisions. Existing workspaces start with an empty registry.

URLs, commands and arguments are plain text in the workspace and desktop connection. Leave out passwords and tokens. The editor limits each encoded definition to 16 KiB.
