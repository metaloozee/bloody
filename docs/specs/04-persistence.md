# 04 · Workspace persistence

The background service is the sole writer. SQLite is the source of truth, and the service reconstructs the desktop’s JSON view from the database. The local conversation survives changes in provider session.

## Schema version 1

| Records | Stored relationship |
| --- | --- |
| `workspace`, `connections` | The workspace identifies the chief, onboarding progress and selected Codex connection. |
| `bots`, `threads` | Each bot has one main thread. Each side thread references its parent and owner. The parent’s message history records the thread’s card. Threads retain the latest work state. Bot and thread IDs are stable across restarts. |
| `messages`, `memories`, `decisions` | Messages and approval decisions are ordered within a thread. Decisions retain the tool kind and outcome. Memory is keyed by bot and a stable memory ID. |
| `sessions` | At most one current Codex session per thread. Retired references remain associated with their thread. |

A thread also records whether its outcome still has to reach its bot, and a main thread records the outcomes waiting for it and whether it owes the user a report. These survive a restart. Workspaces from before they existed start with nothing owed.

The service commits each durable update before dispatching its provider request. SQLite uses write-ahead logging and foreign keys. Streamed reply fragments are provisional. The serialized workspace view has a 16 MiB service buffer.

## Upgrade from the preview

1. Finish or interrupt active work. Close the desktop and stop the corresponding `bloodyd` process.
2. Back up `workspace.sqlite` from the existing data directory before upgrading if you need to be able to roll back.
3. Build or install both new binaries and open Bloody with the same `XDG_DATA_HOME`. The service upgrades the database before accepting work.

The service imports the preview’s `workspace(id, data)` table in one transaction and preserves the original snapshot in `legacy_workspace`. The upgrade sets `PRAGMA user_version` to `1`. A failed migration rolls back the import. If you roll back the binaries, stop `bloodyd` and open the pre-upgrade backup with the preview.
