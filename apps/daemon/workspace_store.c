#include "workspace_store.h"
#include <fcntl.h>
#include <libgen.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { SCHEMA_VERSION = 2 };

static const char schema[] =
    "CREATE TABLE connections ("
    " id INTEGER PRIMARY KEY, provider TEXT NOT NULL, billing_route TEXT NOT NULL,"
    " account_ref TEXT NOT NULL, account_user_id TEXT NOT NULL,"
    " account_workspace_id TEXT NOT NULL,"
    " UNIQUE(provider, billing_route, account_ref, account_user_id, account_workspace_id)"
    ");"
    "CREATE TABLE bots ("
    " id INTEGER PRIMARY KEY CHECK(id > 0),"
    " name TEXT NOT NULL CHECK(length(trim(name)) > 0),"
    " instructions TEXT NOT NULL,"
    " permission TEXT NOT NULL CHECK(permission IN ('AskMe','ApproveForMe','FullAccess')),"
    " model TEXT NOT NULL, next_memory_id INTEGER NOT NULL CHECK(next_memory_id > 0),"
    " CHECK(id <> 1 OR name = 'Bloody')"
    ");"
    "CREATE TABLE workspace ("
    " id INTEGER PRIMARY KEY CHECK(id = 1),"
    " chief_bot_id INTEGER NOT NULL CHECK(chief_bot_id = 1) REFERENCES bots(id),"
    " connection_id INTEGER REFERENCES connections(id),"
    " user_name TEXT NOT NULL, purpose TEXT NOT NULL,"
    " onboarding INTEGER NOT NULL CHECK(onboarding BETWEEN 0 AND 2),"
    " extra TEXT NOT NULL CHECK(json_type(extra) = 'object')"
    ");"
    "CREATE TABLE threads ("
    " id INTEGER PRIMARY KEY CHECK(id > 0), bot_id INTEGER NOT NULL REFERENCES bots(id),"
    " parent_id INTEGER, title TEXT, instructions_override TEXT,"
    " permission_override TEXT CHECK(permission_override IN ('AskMe','ApproveForMe','FullAccess')),"
    " model_override TEXT, turn TEXT NOT NULL, approval TEXT NOT NULL, action TEXT NOT NULL,"
    " state TEXT NOT NULL CHECK(state IN ('','running','waiting','completed','interrupted','failed')),"
    " extra TEXT NOT NULL CHECK(json_type(extra) = 'object'),"
    " UNIQUE(id, bot_id), FOREIGN KEY(parent_id, bot_id) REFERENCES threads(id, bot_id),"
    " CHECK((parent_id IS NULL AND bot_id = id AND title IS NULL) OR"
    "       (parent_id IS NOT NULL AND parent_id > 0 AND parent_id < id AND title IS NOT NULL AND length(trim(title)) > 0))"
    ");"
    "CREATE UNIQUE INDEX one_main_thread ON threads(bot_id) WHERE parent_id IS NULL;"
    "CREATE TABLE messages ("
    " thread_id INTEGER NOT NULL REFERENCES threads(id),"
    " sequence INTEGER NOT NULL CHECK(sequence > 0),"
    " author TEXT NOT NULL CHECK(author IN ('user','bot')), bot_id INTEGER REFERENCES bots(id),"
    " text TEXT NOT NULL CHECK(length(text) > 0), extra TEXT NOT NULL CHECK(json_type(extra) = 'object'),"
    " PRIMARY KEY(thread_id, sequence),"
    " CHECK((author = 'bot') = (bot_id IS NOT NULL)),"
    " FOREIGN KEY(thread_id, bot_id) REFERENCES threads(id, bot_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE memories ("
    " bot_id INTEGER NOT NULL REFERENCES bots(id), id INTEGER NOT NULL CHECK(id > 0),"
    " text TEXT NOT NULL CHECK(length(text) > 0),"
    " extra TEXT NOT NULL CHECK(json_type(extra) = 'object'),"
    " PRIMARY KEY(bot_id, id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE sessions ("
    " id INTEGER PRIMARY KEY, thread_id INTEGER NOT NULL REFERENCES threads(id),"
    " connection_id INTEGER REFERENCES connections(id), remote_ref TEXT NOT NULL CHECK(length(remote_ref) > 0),"
    " model TEXT NOT NULL, current INTEGER NOT NULL CHECK(current IN (0,1))"
    ");"
    "CREATE UNIQUE INDEX session_identity ON sessions(coalesce(connection_id, 0), remote_ref);"
    "CREATE UNIQUE INDEX current_session ON sessions(thread_id) WHERE current = 1;"
    "CREATE TABLE decisions ("
    " thread_id INTEGER NOT NULL REFERENCES threads(id), sequence INTEGER NOT NULL CHECK(sequence > 0),"
    " tool TEXT NOT NULL CHECK(length(tool) > 0), outcome TEXT NOT NULL CHECK(length(outcome) > 0),"
    " extra TEXT NOT NULL CHECK(json_type(extra) = 'object'), PRIMARY KEY(thread_id, sequence)"
    ") WITHOUT ROWID;";

/* Version 2 lets a bot work in a thread another bot started and lets both write there.
   SQLite can't change a table's constraints, so both tables are rebuilt. */
static const char upgrade_to_2[] =
    "CREATE TABLE threads_next ("
    " id INTEGER PRIMARY KEY CHECK(id > 0), bot_id INTEGER NOT NULL REFERENCES bots(id),"
    " parent_id INTEGER REFERENCES threads(id), title TEXT, instructions_override TEXT,"
    " permission_override TEXT CHECK(permission_override IN ('AskMe','ApproveForMe','FullAccess')),"
    " model_override TEXT, turn TEXT NOT NULL, approval TEXT NOT NULL, action TEXT NOT NULL,"
    " state TEXT NOT NULL CHECK(state IN ('','running','waiting','completed','interrupted','failed')),"
    " extra TEXT NOT NULL CHECK(json_type(extra) = 'object'),"
    " CHECK((parent_id IS NULL AND bot_id = id AND title IS NULL) OR"
    " (parent_id IS NOT NULL AND parent_id < id AND title IS NOT NULL))"
    ");"
    "INSERT INTO threads_next SELECT id,bot_id,parent_id,title,instructions_override,permission_override,"
    " model_override,turn,approval,action,state,extra FROM threads;"
    "DROP TABLE threads; ALTER TABLE threads_next RENAME TO threads;"
    "CREATE TABLE messages_next ("
    " thread_id INTEGER NOT NULL REFERENCES threads(id),"
    " sequence INTEGER NOT NULL CHECK(sequence > 0),"
    " author TEXT NOT NULL CHECK(author IN ('user','bot')), bot_id INTEGER REFERENCES bots(id),"
    " text TEXT NOT NULL CHECK(length(text) > 0), extra TEXT NOT NULL CHECK(json_type(extra) = 'object'),"
    " PRIMARY KEY(thread_id, sequence), CHECK((author = 'bot') = (bot_id IS NOT NULL))"
    ") WITHOUT ROWID;"
    "INSERT INTO messages_next SELECT thread_id,sequence,author,bot_id,text,extra FROM messages;"
    "DROP TABLE messages; ALTER TABLE messages_next RENAME TO messages;"
    "CREATE TRIGGER message_author AFTER INSERT ON messages WHEN NEW.author='bot' AND NOT EXISTS ("
    " SELECT 1 FROM threads t LEFT JOIN threads p ON p.id=t.parent_id"
    " WHERE t.id=NEW.thread_id AND NEW.bot_id IN (t.bot_id,p.bot_id)"
    ") BEGIN SELECT RAISE(ABORT,'A message names a bot outside its thread'); END;";

static const char staging[] =
    "CREATE TEMP TABLE incoming_snapshot ("
    " id INTEGER PRIMARY KEY DEFAULT 1 CHECK(id = 1),"
    " data TEXT NOT NULL CHECK(json_type(data) IS 'object' AND"
    " json_type(data,'$.threads') IS 'array' AND json_array_length(data,'$.threads') > 0)"
    ");"
    "CREATE TEMP TABLE incoming_threads ("
    " id INTEGER PRIMARY KEY, parent_id INTEGER, data TEXT NOT NULL CHECK(json_type(data) IS 'object'),"
    " CHECK(parent_id IS NULL OR (typeof(parent_id) = 'integer' AND parent_id > 0 AND parent_id < id)),"
    " CHECK(json_type(data,'$.parent') IS NULL OR json_type(data,'$.parent') = 'integer'),"
    " CHECK(json_type(data,'$.name') IS 'text'),"
    " CHECK(json_type(data,'$.instructions') IS 'text'),"
    " CHECK(json_type(data,'$.history') IS NULL OR json_type(data,'$.history') = 'array'),"
    " CHECK(json_type(data,'$.memory') IS NULL OR json_type(data,'$.memory') = 'array'),"
    " CHECK(parent_id IS NULL OR coalesce(json_array_length(data,'$.memory'),0) = 0),"
    " CHECK(json_type(data,'$.decisions') IS NULL OR json_type(data,'$.decisions') = 'array')"
    ");"
    "CREATE TEMP VIEW incoming_workspace AS"
    " SELECT data, coalesce(data->>'$.account','') AS account_ref,"
    " coalesce(data->>'$.account_user_id','') AS account_user_id,"
    " coalesce(data->>'$.account_workspace_id','') AS account_workspace_id"
    " FROM incoming_snapshot;"
    "CREATE TEMP VIEW thread_values AS"
    " WITH RECURSIVE ancestry(id, bot_id) AS ("
    "   SELECT id,id FROM incoming_threads WHERE parent_id IS NULL"
    "   UNION ALL SELECT t.id,coalesce(nullif(t.data->>'$.owner',0),a.bot_id) FROM incoming_threads t JOIN ancestry a ON a.id=t.parent_id"
    " ) SELECT t.id, a.bot_id, t.parent_id, t.data, data->>'$.name' AS name,"
    " data->>'$.instructions' AS instructions, coalesce(data->>'$.model','') AS model,"
    " coalesce(data->>'$.permission','ApproveForMe') AS permission,"
    " coalesce(data->>'$.session','') AS session, coalesce(data->>'$.next_memory_id',1) AS next_memory_id"
    " FROM incoming_threads t JOIN ancestry a ON a.id=t.id;"
    /* Filled for each save. A view of connections would stop the upgrades from renaming tables. */
    "CREATE TEMP TABLE thread_sessions (id INTEGER PRIMARY KEY, session TEXT, model TEXT, connection_id INTEGER);"
    "CREATE TEMP TABLE snapshot_valid ("
    " valid INTEGER CHECK(valid = 1)"
    ");";

static const char store_snapshot[] =
    "INSERT INTO incoming_threads(id,parent_id,data)"
    " SELECT j.key+1, nullif(j.value->>'$.parent',0), CASE WHEN j.type='object' THEN j.value END"
    " FROM incoming_snapshot i, json_each(i.data,'$.threads') j;"
    "INSERT INTO snapshot_valid VALUES (NOT EXISTS ("
    " SELECT 1 FROM incoming_threads t LEFT JOIN incoming_threads p ON t.parent_id=p.id"
    " WHERE t.parent_id IS NOT NULL AND p.id IS NULL"
    ") AND NOT EXISTS ("
    " SELECT 1 FROM threads t LEFT JOIN incoming_threads i ON i.id=t.id"
    " WHERE i.id IS NULL OR t.parent_id IS NOT i.parent_id"
    ") AND NOT EXISTS ("
    " SELECT 1 FROM threads t JOIN thread_values v ON v.id=t.id WHERE v.bot_id <> t.bot_id"
    "));"
    "INSERT INTO connections(provider,billing_route,account_ref,account_user_id,account_workspace_id)"
    " SELECT 'codex','chatgpt',account_ref,account_user_id,account_workspace_id"
    " FROM incoming_workspace WHERE account_ref <> '' ON CONFLICT DO NOTHING;"
    "INSERT INTO connections(provider,billing_route,account_ref,account_user_id,account_workspace_id)"
    " SELECT 'claude','claude',data->>'$.claude.account','',''"
    " FROM incoming_snapshot WHERE coalesce(data->>'$.claude.account','') <> '' ON CONFLICT DO NOTHING;"
    "INSERT INTO bots(id,name,instructions,permission,model,next_memory_id)"
    " SELECT id,name,instructions,permission,model,next_memory_id FROM thread_values WHERE parent_id IS NULL"
    " ON CONFLICT(id) DO UPDATE SET name=excluded.name, instructions=excluded.instructions,"
    " permission=excluded.permission, model=excluded.model, next_memory_id=excluded.next_memory_id"
    " WHERE (bots.name,bots.instructions,bots.permission,bots.model,bots.next_memory_id) IS NOT"
    " (excluded.name,excluded.instructions,excluded.permission,excluded.model,excluded.next_memory_id);"
    "INSERT INTO workspace(id,chief_bot_id,connection_id,user_name,purpose,onboarding,extra)"
    " SELECT 1,1,c.id,coalesce(i.data->>'$.user',''),coalesce(i.data->>'$.purpose',''),"
    " coalesce(i.data->>'$.onboarding',0), json_remove(i.data,'$.threads','$.user','$.purpose',"
    " '$.account','$.account_user_id','$.account_workspace_id','$.onboarding')"
    " FROM incoming_workspace i LEFT JOIN connections c ON c.provider='codex' AND c.billing_route='chatgpt'"
    " AND c.account_ref=i.account_ref AND c.account_user_id=i.account_user_id"
    " AND c.account_workspace_id=i.account_workspace_id WHERE 1"
    " ON CONFLICT(id) DO UPDATE SET connection_id=excluded.connection_id,user_name=excluded.user_name,"
    " purpose=excluded.purpose,onboarding=excluded.onboarding,extra=excluded.extra"
    " WHERE (workspace.connection_id,workspace.user_name,workspace.purpose,workspace.onboarding,workspace.extra) IS NOT"
    " (excluded.connection_id,excluded.user_name,excluded.purpose,excluded.onboarding,excluded.extra);"
    "INSERT INTO threads(id,bot_id,parent_id,title,instructions_override,permission_override,model_override,"
    " turn,approval,action,state,extra)"
    " SELECT t.id,t.bot_id,t.parent_id,CASE WHEN t.parent_id IS NOT NULL THEN t.name END,"
    " CASE WHEN t.instructions <> b.instructions THEN t.instructions END,"
    " CASE WHEN t.permission <> b.permission THEN t.permission END,"
    " CASE WHEN t.model <> b.model THEN t.model END,"
    " coalesce(t.data->>'$.turn',''),coalesce(t.data->>'$.approval',''),coalesce(t.data->>'$.action',''),"
    " coalesce(t.data->>'$.state',''), json_remove(t.data,'$.parent','$.owner','$.name','$.instructions','$.model',"
    " '$.permission','$.session','$.history','$.memory','$.next_memory_id','$.decisions','$.turn','$.approval','$.action','$.state')"
    " FROM thread_values t JOIN bots b ON b.id=t.bot_id WHERE 1 ORDER BY t.id"
    " ON CONFLICT(id) DO UPDATE SET title=excluded.title,instructions_override=excluded.instructions_override,"
    " permission_override=excluded.permission_override,model_override=excluded.model_override,turn=excluded.turn,"
    " approval=excluded.approval,action=excluded.action,state=excluded.state,extra=excluded.extra"
    " WHERE (threads.title,threads.instructions_override,threads.permission_override,threads.model_override,"
    " threads.turn,threads.approval,threads.action,threads.state,threads.extra) IS NOT"
    " (excluded.title,excluded.instructions_override,excluded.permission_override,excluded.model_override,"
    " excluded.turn,excluded.approval,excluded.action,excluded.state,excluded.extra);"
    /* A session belongs to the account of the program that holds it. */
    "INSERT INTO thread_sessions(id,session,model,connection_id)"
    " SELECT t.id,t.session,t.model,CASE WHEN t.data->>'$.provider'='Claude' THEN ("
    "   SELECT c.id FROM connections c, incoming_snapshot i"
    "   WHERE c.provider='claude' AND c.account_ref=i.data->>'$.claude.account'"
    " ) ELSE w.connection_id END FROM thread_values t, workspace w;"
    "UPDATE sessions SET current=0 WHERE current=1 AND NOT EXISTS ("
    " SELECT 1 FROM thread_sessions t"
    " WHERE t.id=sessions.thread_id AND t.session=sessions.remote_ref AND t.connection_id IS sessions.connection_id"
    ");"
    "UPDATE sessions SET current=1 WHERE current=0 AND EXISTS ("
    " SELECT 1 FROM thread_sessions t"
    " WHERE t.id=sessions.thread_id AND t.session=sessions.remote_ref AND t.connection_id IS sessions.connection_id"
    ");"
    "INSERT INTO sessions(thread_id,connection_id,remote_ref,model,current)"
    " SELECT t.id,t.connection_id,t.session,t.model,1 FROM thread_sessions t"
    " WHERE t.session <> '' AND NOT EXISTS (SELECT 1 FROM sessions s WHERE s.thread_id=t.id AND s.current=1);"
    "INSERT INTO snapshot_valid VALUES (NOT EXISTS ("
    " SELECT 1 FROM messages m JOIN incoming_threads t ON t.id=m.thread_id"
    " WHERE m.sequence > coalesce(json_array_length(t.data,'$.history'),0)"
    ") AND NOT EXISTS ("
    " SELECT 1 FROM decisions d JOIN incoming_threads t ON t.id=d.thread_id"
    " WHERE d.sequence > coalesce(json_array_length(t.data,'$.decisions'),0)"
    "));"
    "INSERT INTO messages(thread_id,sequence,author,bot_id,text,extra)"
    " SELECT t.id,j.key+1,CASE json_type(j.value,'$.mine') WHEN 'true' THEN 'user' WHEN 'false' THEN 'bot' END,"
    " CASE WHEN json_type(j.value,'$.mine')='false' THEN coalesce(nullif(j.value->>'$.from',0),t.bot_id) END,"
    " CASE WHEN j.type='object' AND json_type(j.value,'$.text')='text' THEN j.value->>'$.text' END,"
    " json_remove(j.value,'$.mine','$.text','$.from')"
    " FROM incoming_threads i JOIN threads t ON t.id=i.id, json_each(i.data,'$.history') j WHERE 1"
    " ON CONFLICT(thread_id,sequence) DO UPDATE SET author=excluded.author,bot_id=excluded.bot_id,"
    " text=excluded.text,extra=excluded.extra"
    " WHERE (messages.author,messages.bot_id,messages.text,messages.extra) IS NOT"
    " (excluded.author,excluded.bot_id,excluded.text,excluded.extra);"
    "INSERT INTO decisions(thread_id,sequence,tool,outcome,extra)"
    " SELECT i.id,j.key+1,CASE WHEN j.type='object' AND json_type(j.value,'$.tool')='text' THEN j.value->>'$.tool' END,"
    " CASE WHEN json_type(j.value,'$.outcome')='text' THEN j.value->>'$.outcome' END,"
    " json_remove(j.value,'$.tool','$.outcome')"
    " FROM incoming_threads i, json_each(i.data,'$.decisions') j WHERE 1"
    " ON CONFLICT(thread_id,sequence) DO UPDATE SET tool=excluded.tool,outcome=excluded.outcome,extra=excluded.extra"
    " WHERE (decisions.tool,decisions.outcome,decisions.extra) IS NOT (excluded.tool,excluded.outcome,excluded.extra);"
    "INSERT INTO memories(bot_id,id,text,extra)"
    " SELECT i.id, CASE WHEN json_type(j.value,'$.id')='integer' AND (j.value->>'$.id') > 0"
    " AND (j.value->>'$.id') < (SELECT next_memory_id FROM bots WHERE id=i.id) THEN j.value->>'$.id' ELSE 0 END,"
    " CASE WHEN j.type='object' AND json_type(j.value,'$.text')='text' THEN j.value->>'$.text' END,"
    " json_remove(j.value,'$.id','$.text')"
    " FROM incoming_threads i, json_each(i.data,'$.memory') j WHERE 1"
    " ON CONFLICT(bot_id,id) DO UPDATE SET text=excluded.text,extra=excluded.extra"
    " WHERE (memories.text,memories.extra) IS NOT (excluded.text,excluded.extra);"
    "DELETE FROM memories AS m WHERE NOT EXISTS ("
    " SELECT 1 FROM incoming_threads i, json_each(i.data,'$.memory') j WHERE i.id=m.bot_id AND (j.value->>'$.id')=m.id"
    ");"
    "DELETE FROM thread_sessions; DELETE FROM incoming_threads; DELETE FROM incoming_snapshot; DELETE FROM snapshot_valid;";

static const char load_snapshot[] =
    "SELECT json_set(w.extra,'$.user',w.user_name,'$.purpose',w.purpose,'$.onboarding',w.onboarding,"
    " '$.account',coalesce(c.account_ref,''),'$.account_user_id',coalesce(c.account_user_id,''),"
    " '$.account_workspace_id',coalesce(c.account_workspace_id,''),'$.threads',json(("
    " SELECT json_group_array(json(data)) FROM ("
    " SELECT json_set(t.extra,'$.parent',coalesce(t.parent_id,0),'$.owner',"
    " CASE WHEN t.bot_id <> p.bot_id THEN t.bot_id ELSE 0 END,'$.name',coalesce(t.title,b.name),"
    " '$.instructions',coalesce(t.instructions_override,b.instructions),"
    " '$.permission',coalesce(t.permission_override,b.permission),'$.model',coalesce(t.model_override,b.model),"
    " '$.session',coalesce(s.remote_ref,''),'$.turn',t.turn,'$.approval',t.approval,'$.action',t.action,'$.state',t.state,"
    " '$.history',json((SELECT json_group_array(json(message)) FROM ("
    "   SELECT json_set(m.extra,'$.mine',json(CASE WHEN m.author='user' THEN 'true' ELSE 'false' END),'$.text',m.text,'$.from',"
    "     CASE WHEN m.bot_id <> t.bot_id THEN m.bot_id ELSE 0 END) AS message"
    "   FROM messages m WHERE m.thread_id=t.id ORDER BY m.sequence"
    " ))),'$.memory',json((SELECT json_group_array(json(memory)) FROM ("
    "   SELECT json_set(m.extra,'$.id',m.id,'$.text',m.text) AS memory"
    "   FROM memories m WHERE m.bot_id=t.id AND t.parent_id IS NULL ORDER BY m.id"
    " ))),'$.next_memory_id',CASE WHEN t.parent_id IS NULL THEN b.next_memory_id ELSE 1 END,"
    " '$.decisions',json((SELECT json_group_array(json(decision)) FROM ("
    "   SELECT json_set(d.extra,'$.tool',d.tool,'$.outcome',d.outcome) AS decision"
    "   FROM decisions d WHERE d.thread_id=t.id ORDER BY d.sequence"
    " )))) AS data FROM threads t JOIN bots b ON b.id=t.bot_id LEFT JOIN threads p ON p.id=t.parent_id"
    " LEFT JOIN sessions s ON s.thread_id=t.id AND s.current=1 ORDER BY t.id"
    " )))) FROM workspace w LEFT JOIN connections c ON c.id=w.connection_id WHERE w.id=1";

static int execute(sqlite3 *db, const char *sql) {
  char *error = NULL;
  if (sqlite3_exec(db, sql, NULL, NULL, &error) == SQLITE_OK)
    return 1;
  fprintf(stderr, "Workspace SQLite error: %s\n", error ? error : sqlite3_errmsg(db));
  sqlite3_free(error);
  return 0;
}

static int commit(sqlite3 *db, int saved) {
  if (saved && execute(db, "COMMIT"))
    return 1;
  execute(db, "ROLLBACK");
  return 0;
}

int workspace_save(sqlite3 *db, const char *data, size_t size) {
  if (!execute(db, "BEGIN IMMEDIATE"))
    return 0;
  sqlite3_stmt *insert = NULL;
  int saved = sqlite3_prepare_v2(db, "INSERT INTO incoming_snapshot(data) VALUES (?)", -1, &insert, NULL) == SQLITE_OK &&
              sqlite3_bind_text64(insert, 1, data, size, SQLITE_STATIC, SQLITE_UTF8) == SQLITE_OK &&
              sqlite3_step(insert) == SQLITE_DONE;
  if (!saved)
    fprintf(stderr, "Invalid workspace snapshot: %s\n", sqlite3_errmsg(db));
  sqlite3_finalize(insert);
  return commit(db, saved && execute(db, store_snapshot));
}

int workspace_load(sqlite3 *db, char *data, size_t capacity) {
  sqlite3_stmt *query = NULL;
  int result = -1;
  if (sqlite3_prepare_v2(db, load_snapshot, -1, &query, NULL) == SQLITE_OK) {
    int code = sqlite3_step(query);
    if (code == SQLITE_DONE) {
      result = 0;
    } else if (code == SQLITE_ROW) {
      const unsigned char *snapshot = sqlite3_column_text(query, 0);
      int size = sqlite3_column_bytes(query, 0);
      if (snapshot && size > 0 && (size_t)size <= capacity) {
        memcpy(data, snapshot, size);
        result = size;
      } else {
        fprintf(stderr, "Workspace snapshot exceeds the service buffer or is unreadable\n");
      }
    }
  }
  if (result < 0)
    fprintf(stderr, "Unable to load workspace: %s\n", sqlite3_errmsg(db));
  sqlite3_finalize(query);
  return result;
}

static int read_integer(sqlite3 *db, const char *sql) {
  sqlite3_stmt *query = NULL;
  int result = -1;
  if (sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK &&
      sqlite3_step(query) == SQLITE_ROW)
    result = sqlite3_column_int(query, 0);
  sqlite3_finalize(query);
  return result;
}

static int check_migrated_snapshot(sqlite3 *db) {
  sqlite3_stmt *query = NULL;
  int code = sqlite3_prepare_v2(db, load_snapshot, -1, &query, NULL);
  int valid = 0;
  if (code == SQLITE_OK) {
    code = sqlite3_step(query);
    int size = code == SQLITE_ROW ? sqlite3_column_bytes(query, 0) : 0;
    valid = code == SQLITE_DONE || (size > 0 && size <= 16777216);
  }
  if (!valid)
    fprintf(stderr, "Migrated workspace is unreadable or exceeds the 16 MiB service buffer\n");
  sqlite3_finalize(query);
  return valid;
}

static int migrate(sqlite3 *db) {
  if (!execute(db, "BEGIN IMMEDIATE"))
    return 0;
  int version = read_integer(db, "PRAGMA user_version");
  if (version == SCHEMA_VERSION)
    return commit(db, 1);
  if (version < 0 || version > SCHEMA_VERSION) {
    fprintf(stderr, "Unsupported workspace schema version %d\n", version);
    return commit(db, 0);
  }
  int legacy = 0, saved = 1;
  if (version == 0) {
    legacy = read_integer(db, "SELECT count(*) FROM sqlite_schema WHERE type='table' AND name='workspace'");
    int objects = read_integer(db, "SELECT count(*) FROM sqlite_schema WHERE name NOT GLOB 'sqlite_*'");
    if (legacy < 0 || objects != legacy) {
      fprintf(stderr, "Unrecognized workspace schema\n");
      return commit(db, 0);
    }
    saved = (!legacy || execute(db, "ALTER TABLE workspace RENAME TO legacy_workspace")) &&
            execute(db, schema);
  }
  if (version < 2)
    saved = saved && execute(db, upgrade_to_2);
  if (legacy)
    saved = saved &&
            execute(db, "INSERT INTO incoming_snapshot(data) SELECT CASE WHEN id=1 THEN data END FROM legacy_workspace") &&
            execute(db, store_snapshot);
  if (saved && read_integer(db, "SELECT count(*) FROM pragma_foreign_key_check") != 0) {
    fprintf(stderr, "Migrated workspace failed its foreign key check\n");
    saved = 0;
  }
  char set_version[48];
  snprintf(set_version, sizeof set_version, "PRAGMA user_version=%d", SCHEMA_VERSION);
  return commit(db, saved && check_migrated_snapshot(db) && execute(db, set_version));
}

static int sync_path(const char *path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  int synced = fd >= 0 && fsync(fd) == 0;
  if (fd >= 0)
    close(fd);
  return synced;
}

/* Keep one copy from before an upgrade, so older binaries can still open it.
   It gets its name only once it is complete and on disk. */
static int back_up(sqlite3 *db, const char *path) {
  int version = read_integer(db, "PRAGMA user_version");
  if (version < 1 || version >= SCHEMA_VERSION)
    return 1;
  char *copy = sqlite3_mprintf("%s.v%d", path, version);
  char *part = sqlite3_mprintf("%s.v%d.part", path, version);
  char *folder = sqlite3_mprintf("%s", path);
  char *sql = sqlite3_mprintf("VACUUM INTO %Q", part);
  int saved = copy && part && folder && sql;
  if (saved && access(copy, F_OK) != 0) {
    unlink(part);
    saved = execute(db, sql) && sync_path(part) && rename(part, copy) == 0 && sync_path(dirname(folder));
    if (!saved)
      fprintf(stderr, "Unable to copy the workspace before its upgrade\n");
  }
  sqlite3_free(sql);
  sqlite3_free(folder);
  sqlite3_free(part);
  sqlite3_free(copy);
  return saved;
}

sqlite3 *workspace_open(const char *path) {
  sqlite3 *db = NULL;
  if (sqlite3_open(path, &db) != SQLITE_OK || sqlite3_busy_timeout(db, 5000) != SQLITE_OK) {
    fprintf(stderr, "Unable to open workspace %s: %s\n", path, db ? sqlite3_errmsg(db) : "out of memory");
  } else if (execute(db, "PRAGMA foreign_keys=OFF; PRAGMA synchronous=FULL") && back_up(db, path) &&
             execute(db, staging) && migrate(db) && execute(db, "PRAGMA foreign_keys=ON")) {
    if (read_integer(db, "SELECT count(*) FROM pragma_foreign_key_check") != 0)
      fprintf(stderr, "Workspace failed its foreign key check\n");
    else if (execute(db, "PRAGMA journal_mode=WAL"))
      return db;
  }
  sqlite3_close(db);
  return NULL;
}
