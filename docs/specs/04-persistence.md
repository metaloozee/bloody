# 04 · Workspace persistence

The background service is the sole writer. SQLite is the source of truth, and the service reconstructs the desktop’s JSON view from the database. The local conversation survives changes in provider session.

## Schema version 2

| Records | Stored relationship |
| --- | --- |
| `workspace`, `connections` | The workspace identifies the chief, onboarding progress and selected Codex connection. Claude has a connection of its own. |
| `bots`, `threads` | Each bot has one main thread. Each side thread references its parent and the bot that works in it, which can differ from the parent’s bot. The parent’s message history records the thread’s card. Threads retain the latest work state. Bot and thread IDs are stable across restarts. |
| `messages`, `memories`, `decisions` | Messages and approval decisions are ordered within a thread. A bot’s message names its author, which must be the thread’s bot or the bot that asked for the work. Decisions retain the tool kind and outcome. Memory is keyed by bot and a stable memory ID. |
| `sessions` | At most one current provider session per thread, filed under the account of the provider that holds it. Retired references remain associated with their thread. |

A thread also records whether its outcome still has to reach its bot, and a main thread records the outcomes waiting for it and whether it owes the user a report. The outcomes in a report under way are kept until its reply is saved. These survive a restart. Workspaces from before they existed start with nothing owed.

Two records use the `extra` column of `messages` and `threads`:

- **Ended work.** The line left by a turn that ended without a reply is a bot’s message marked with its outcome: failed, interrupted, waiting or stopped. A partial reply is a bot’s message marked unfinished. The service saves both in the same commit as the thread’s new state, so a restart can’t separate them. [ADR 0005](../adr/0005-ended-work-leaves-a-line.md)
- **Unsent drafts.** Each thread keeps the text in its composer. The desktop sends it to the service half a second after typing stops, and at once when the window closes. The service saves it without starting work, and clears it in the same commit that records the sent message. It is plain text, like the messages beside it, and is never sent to a provider, shown in a notification or included in what a bot receives.

The service commits each durable update before dispatching its provider request. SQLite uses write-ahead logging and foreign keys. Streamed reply fragments are provisional and never start work. The serialized workspace view has a 16 MiB service buffer.

## Secrets

Secret values for MCP servers are in `mcp-secrets.json` beside the database, in plain text with mode 0600. The database and the desktop hold only their names. The service writes the file before the server that needs it, and removes values no server uses once the workspace is saved. If the file can’t be read, the servers that need it stop working until the values are entered again. [MCP servers](10-mcp-servers.md)

## Upgrades

The service upgrades the database when it starts, in one transaction, and leaves it untouched if anything fails. Version 2 rebuilds `threads` and `messages` so that two bots can write in one thread. Before upgrading a version 1 database the service copies it to `workspace.sqlite.v1` beside the original. The copy gets that name only once it is complete. The copy holds the same plain-text data. Delete it once you no longer need it. To go back, stop `bloodyd`, put the copy in place of `workspace.sqlite`, remove any `-wal` and `-shm` files and start the older binaries.

## Upgrade from the preview

1. Finish or interrupt active work. Close the desktop and stop the corresponding `bloodyd` process.
2. Back up `workspace.sqlite` from the existing data directory before upgrading if you need to be able to roll back.
3. Build or install both new binaries and open Bloody with the same `XDG_DATA_HOME`. The service upgrades the database before accepting work.

The service imports the preview’s `workspace(id, data)` table in one transaction and preserves the original snapshot in `legacy_workspace`. A failed migration rolls back the import. If you roll back the binaries, stop `bloodyd` and open the pre-upgrade backup with the preview.
