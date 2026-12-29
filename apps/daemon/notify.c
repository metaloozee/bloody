#include "notify.h"
#include <gio/gio.h>

/* Desktop notifications over the session bus. Everything runs on the default main context. */
#define SERVICE "org.freedesktop.Notifications", "/org/freedesktop/Notifications"
#define INTERFACE "org.freedesktop.Notifications"

typedef struct {
  uint64_t root, thread;
  char *title, *body;
  guint32 id;
  gboolean withdrawn, sending;
} Note;

static GDBusConnection *bus;
static GPtrArray *notes;
static NotifyOpen on_open;
static gboolean started, ready, markup;
static char *token;

static void free_note(gpointer data) {
  Note *note = data;
  g_free(note->title);
  g_free(note->body);
  g_free(note);
}

static void close_note(guint32 id) {
  g_dbus_connection_call(bus, SERVICE, INTERFACE, "CloseNotification", g_variant_new("(u)", id),
                         NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void sent(GObject *source, GAsyncResult *result, gpointer data) {
  Note *note = data;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish(bus, result, NULL);
  note->sending = FALSE;
  if (reply)
    g_variant_get(reply, "(u)", &note->id);
  if (reply && !note->withdrawn)
    return;
  if (reply)
    close_note(note->id);
  g_ptr_array_remove(notes, note);
}

static void send(Note *note) {
  GVariantBuilder actions, hints;
  g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
  g_variant_builder_add(&actions, "s", "default");
  g_variant_builder_add(&actions, "s", "Open");
  g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
  g_variant_builder_add(&hints, "{sv}", "desktop-entry", g_variant_new_string("bloody"));
  g_variant_builder_add(&hints, "{sv}", "category", g_variant_new_string("im.received"));
  g_autofree char *body = markup ? g_markup_escape_text(note->body, -1) : g_strdup(note->body);
  note->sending = TRUE;
  g_dbus_connection_call(bus, SERVICE, INTERFACE, "Notify",
                         g_variant_new("(susssasa{sv}i)", "Bloody", 0u, "bloody", note->title,
                                       body, &actions, &hints, -1),
                         G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, sent, note);
}

static Note *find(guint32 id) {
  for (guint i = 0; id && i < notes->len; i++) {
    Note *note = g_ptr_array_index(notes, i);
    if (note->id == id)
      return note;
  }
  return NULL;
}

static void signaled(GDBusConnection *c, const char *sender, const char *path, const char *interface,
                     const char *name, GVariant *parameters, gpointer unused) {
  if (!g_variant_check_format_string(parameters, "(us)", FALSE) &&
      !g_variant_check_format_string(parameters, "(uu)", FALSE))
    return;
  guint32 id;
  g_variant_get_child(parameters, 0, "u", &id);
  Note *note = find(id);
  if (!note)
    return;
  if (!strcmp(name, "ActivationToken")) {
    g_free(token);
    g_variant_get_child(parameters, 1, "s", &token);
  } else if (!strcmp(name, "ActionInvoked")) {
    on_open(note->root, note->thread, token ? token : "");
    g_clear_pointer(&token, g_free);
    notify_withdraw(note->thread);
  } else if (!strcmp(name, "NotificationClosed")) {
    g_ptr_array_remove(notes, note);
  }
}

static void learned(GObject *source, GAsyncResult *result, gpointer unused) {
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish(bus, result, NULL);
  if (reply) {
    g_autofree const char **names = NULL;
    g_variant_get(reply, "(^a&s)", &names);
    markup = g_strv_contains(names, "body-markup");
  }
  ready = TRUE;
  for (guint i = 0; i < notes->len; i++)
    send(g_ptr_array_index(notes, i));
}

static void joined(GObject *source, GAsyncResult *result, gpointer unused) {
  bus = g_bus_get_finish(result, NULL);
  if (!bus) {
    /* The next notification tries again. */
    started = FALSE;
    g_ptr_array_set_size(notes, 0);
    return;
  }
  g_dbus_connection_set_exit_on_close(bus, FALSE);
  g_dbus_connection_signal_subscribe(bus, INTERFACE, INTERFACE, NULL,
                                     "/org/freedesktop/Notifications", NULL,
                                     G_DBUS_SIGNAL_FLAGS_NONE, signaled, NULL, NULL);
  g_dbus_connection_call(bus, SERVICE, INTERFACE, "GetCapabilities", NULL, G_VARIANT_TYPE("(as)"),
                         G_DBUS_CALL_FLAGS_NONE, 2000, NULL, learned, NULL);
}

void notify_start(NotifyOpen open) {
  on_open = open;
  notes = g_ptr_array_new_with_free_func(free_note);
}

/* A conversation has one notification at a time. */
void notify_show(uint64_t root, uint64_t thread, char *title, char *body) {
  notify_withdraw(thread);
  Note *note = g_new0(Note, 1);
  *note = (Note){.root = root, .thread = thread, .title = title, .body = body};
  g_ptr_array_add(notes, note);
  if (ready) {
    send(note);
  } else if (!started) {
    started = TRUE;
    g_bus_get(G_BUS_TYPE_SESSION, NULL, joined, NULL);
  }
}

void notify_withdraw(uint64_t thread) {
  for (guint i = notes->len; i-- > 0;) {
    Note *note = g_ptr_array_index(notes, i);
    if (note->thread != thread)
      continue;
    note->withdrawn = TRUE;
    if (note->sending)
      continue;
    if (note->id)
      close_note(note->id);
    g_ptr_array_remove_index(notes, i);
  }
}
