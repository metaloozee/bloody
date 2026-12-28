#include "desktop.h"
#include <errno.h>
#include <gtk/gtk.h>
#include <json-c/json.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef GtkWidget Widget;
typedef struct {
  GtkTextBuffer *draft;
  char *pending;
  guint pending_timeout;
  guint64 messages, replies, unread, unread_in_sides;
  double scroll;
  gboolean follows, seen;
} Conversation;
typedef struct {
  Widget *box, *title, *role, *list, *scroll, *entry, *entry_scroll,
      *placeholder, *send, *status, *approval, *action, *activity, *tool,
      *composer, *avatar, *recover, *share;
  GPtrArray *bubbles;
  Conversation *chat;
  guint index, rendered;
  gboolean busy, enabled, stopping, retry, adjusting, answered;
  char *token;
} Panel;
typedef struct {
  Widget *button, *avatar, *name, *unread;
} BotButton;
typedef struct {
  uint64_t id;
  char *text;
  gboolean always;
} Memory;

static Panel panels[2], *current;
static Widget *window, *sidebar, *grid, *chief, *threads, *identity,
    *service_notice, *settings_button;
static guint selected, side, rendered_selected, side_count, bot_count,
    memory_count, memory_reserved;
static GPtrArray *models, *bot_buttons, *side_buttons, *memories;
static GHashTable *conversations;
static GList *dialogs;
static Widget *memory_list, *memory_dialog;
static char *model, *account, *connection, *state, *pending_model;
static guint mode, pending_mode;
static gboolean ready, owner_active, workspace_active, has_session,
    pending_settings, memory_changed, has_side, reconnect_available;
static enum { SIDEBAR_AUTO, SIDEBAR_OPEN, SIDEBAR_CLOSED } sidebar_choice;
static const char *permission_names[] = {"Ask me", "Approve for me", "Full access"};
static int fd;
static GString *incoming;

static Widget *box(GtkOrientation direction, int spacing) {
  return gtk_box_new(direction, spacing);
}
static void add(Widget *parent, Widget *child, int expand) {
  gtk_box_pack_start(GTK_BOX(parent), child, expand, expand, 0);
}
static void style(Widget *w, const char *css) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), css);
}
static Widget *label(const char *text, const char *css) {
  Widget *w = gtk_label_new(text);
  style(w, css);
  return w;
}
static Widget *button(const char *text, GCallback cb, void *data) {
  Widget *w = gtk_button_new_with_label(text);
  g_signal_connect(w, "clicked", cb, data);
  return w;
}
static void clear(Widget *w) {
  GList *l = gtk_container_get_children(GTK_CONTAINER(w));
  for (GList *p = l; p; p = p->next)
    gtk_widget_destroy(p->data);
  g_list_free(l);
}
static gboolean same(const char *previous, const char *s, size_t n) {
  return previous && strlen(previous) == n && (!n || !memcmp(previous, s, n));
}
static void replace(char **dst, const char *s, size_t len) {
  if (!same(*dst, s, len)) {
    g_free(*dst);
    *dst = len ? g_strndup(s, len) : g_strdup("");
  }
}
static void set(Widget *w, const char *s, size_t len) {
  if (same(gtk_label_get_text(GTK_LABEL(w)), s, len))
    return;
  g_autofree char *copy = len ? g_strndup(s, len) : g_strdup("");
  gtk_label_set_text(GTK_LABEL(w), copy);
}
static void set_button(Widget *w, const char *s) {
  if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(w)), s))
    gtk_button_set_label(GTK_BUTTON(w), s);
}
static void accessible_name(Widget *w, const char *s) {
  g_object_set(gtk_widget_get_accessible(w), "accessible-name", s, NULL);
}
static char *buffer_text(GtkTextBuffer *buffer) {
  GtkTextIter first, last;
  gtk_text_buffer_get_bounds(buffer, &first, &last);
  return gtk_text_buffer_get_text(buffer, &first, &last, FALSE);
}
static gboolean has_text(const char *s) {
  for (; *s; s = g_utf8_next_char(s))
    if (!g_unichar_isspace(g_utf8_get_char(s)))
      return TRUE;
  return FALSE;
}
static void update_composer(Panel *p) {
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->entry));
  gboolean empty = gtk_text_buffer_get_char_count(buffer) == 0;
  gtk_widget_set_visible(p->placeholder, empty);
  gboolean can_send = FALSE;
  if (ready && p->enabled && p->chat && !p->chat->pending && !empty) {
    g_autofree char *text = buffer_text(buffer);
    can_send = has_text(text);
  }
  gtk_widget_set_sensitive(p->send, ready && (p->busy ? !p->stopping : can_send));
}
static void set_notice(const char *message) {
  gtk_label_set_text(GTK_LABEL(service_notice), message);
  gtk_widget_set_visible(service_notice, *message != '\0');
}
static void suspend(const char *message) {
  ready = FALSE;
  set_notice(message);
  for (GList *d = dialogs; d; d = d->next)
    gtk_dialog_response(GTK_DIALOG(d->data), GTK_RESPONSE_CANCEL);
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++) {
    update_composer(&panels[i]);
    gtk_widget_set_sensitive(panels[i].approval, FALSE);
    gtk_widget_set_sensitive(panels[i].recover, FALSE);
    if (panels[i].share)
      gtk_widget_set_sensitive(panels[i].share, FALSE);
  }
}
static void redraw(void) {
  if (!state || fd < 0)
    return;
  int result = bloody_desktop((uint8_t *)state, strlen(state), selected, side);
  if (result == -1) {
    suspend("Bloody is connected to an older local service. Wait for active work "
            "to finish in the previous version, stop bloodyd, then reopen Bloody.");
  } else if (!result || blood_last_trap_code()) {
    suspend("Bloody could not load the workspace. Reopen Bloody to reconnect.");
  }
}
static struct json_object *request(const char *op, guint i, const char *text) {
  struct json_object *o = json_object_new_object();
  json_object_object_add(o, "op", json_object_new_string(op));
  json_object_object_add(o, "index", json_object_new_int(i));
  json_object_object_add(o, "text", json_object_new_string(text ? text : ""));
  return o;
}
static gboolean send_request(struct json_object *o) {
  if (!ready || fd < 0) {
    json_object_put(o);
    return FALSE;
  }
  const char *body = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
  g_autofree char *line = g_strconcat(body, "\n", NULL);
  json_object_put(o);
  size_t left = strlen(line);
  for (const char *s = line; left;) {
    ssize_t sent = send(fd, s, left, MSG_NOSIGNAL);
    if (sent < 0 && errno == EINTR)
      continue;
    if (sent <= 0) {
      shutdown(fd, SHUT_RDWR);
      suspend("Lost the local service connection. Reopen Bloody to reconnect.");
      return FALSE;
    }
    s += sent;
    left -= sent;
  }
  return TRUE;
}
static gboolean submit(const char *op, guint i, const char *text,
                       const char *key, const char *value) {
  struct json_object *o = request(op, i, text);
  if (key)
    json_object_object_add(o, key, json_object_new_string(value));
  if (!strcmp(op, "settings"))
    json_object_object_add(o, "model", json_object_new_string(text));
  return send_request(o);
}
static void update_sidebar(void) {
  gboolean wide = gtk_widget_get_allocated_width(window) > 1180;
  gtk_widget_set_visible(sidebar, sidebar_choice == SIDEBAR_OPEN ||
                                      (sidebar_choice == SIDEBAR_AUTO &&
                                       (!has_side || wide)));
}
static void window_resize(Widget *w, GtkAllocation *area, gpointer unused) {
  update_sidebar();
}
static void switch_bot(Widget *w, void *id) {
  guint next = GPOINTER_TO_UINT(id);
  if (selected != next) {
    selected = next;
    side = 0;
    sidebar_choice = sidebar_choice == SIDEBAR_CLOSED ? SIDEBAR_CLOSED : SIDEBAR_AUTO;
    redraw();
  }
  gtk_widget_grab_focus(panels[0].entry);
}
static void switch_side(Widget *w, void *id) {
  side = GPOINTER_TO_UINT(id);
  if (sidebar_choice == SIDEBAR_OPEN)
    sidebar_choice = SIDEBAR_AUTO;
  redraw();
  gtk_widget_grab_focus(panels[side != 0].entry);
}
static void toggle(Widget *w, void *data) {
  sidebar_choice = gtk_widget_get_visible(sidebar) ? SIDEBAR_CLOSED : SIDEBAR_OPEN;
  update_sidebar();
}
static void on_decision(Widget *w, Panel *p) {
  if (!p->token || !*p->token)
    return;
  const char *answer = g_object_get_data(G_OBJECT(w), "answer");
  if (submit("answer", p->index, answer, "token", p->token)) {
    p->answered = TRUE;
    gtk_widget_set_sensitive(p->approval, FALSE);
  }
}
static void draft_changed(GtkTextBuffer *buffer, gpointer unused) {
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++)
    if (gtk_text_view_get_buffer(GTK_TEXT_VIEW(panels[i].entry)) == buffer)
      update_composer(&panels[i]);
}
static void limit_draft(GtkTextBuffer *buffer, GtkTextIter *at, gchar *text,
                        gint length, gpointer unused) {
  gint left = 12000 - gtk_text_buffer_get_char_count(buffer);
  if (g_utf8_strlen(text, length) <= left)
    return;
  g_signal_stop_emission_by_name(buffer, "insert-text");
  if (left > 0)
    gtk_text_buffer_insert(buffer, at, text, g_utf8_offset_to_pointer(text, left) - text);
}
static gboolean pending_expired(gpointer data) {
  Conversation *chat = data;
  g_clear_pointer(&chat->pending, g_free);
  chat->pending_timeout = 0;
  draft_changed(chat->draft, NULL);
  return G_SOURCE_REMOVE;
}
static void send_message(Panel *p) {
  if (!ready || !p->enabled || !p->chat || p->chat->pending)
    return;
  g_autofree char *s = buffer_text(p->chat->draft);
  if (!has_text(s))
    return;
  if (submit("send", p->index, s, NULL, NULL)) {
    p->chat->pending = g_steal_pointer(&s);
    p->chat->pending_timeout = g_timeout_add_seconds(3, pending_expired, p->chat);
    update_composer(p);
  }
}
static void composer_action(Widget *w, Panel *p) {
  if (p->busy) {
    if (!p->stopping && submit("stop", p->index, "", NULL, NULL))
      gtk_widget_set_sensitive(p->send, FALSE);
  } else {
    send_message(p);
  }
}
static gboolean composer_key(Widget *w, GdkEventKey *key, Panel *p) {
  if ((key->keyval != GDK_KEY_Return && key->keyval != GDK_KEY_KP_Enter) ||
      (key->state & gtk_accelerator_get_default_mod_mask()))
    return FALSE;
  if (gtk_text_view_im_context_filter_keypress(GTK_TEXT_VIEW(w), key))
    return TRUE;
  if (!p->busy)
    send_message(p);
  return TRUE;
}
static Widget *dialog(const char *title, const char *ok) {
  Widget *d = gtk_dialog_new_with_buttons(
      title, GTK_WINDOW(window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "Cancel",
      GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_OK, NULL);
  gtk_window_set_default_size(GTK_WINDOW(d), 380, -1);
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  gtk_container_set_border_width(GTK_CONTAINER(v), 20);
  gtk_box_set_spacing(GTK_BOX(v), 12);
  return d;
}
static int run_dialog(Widget *d) {
  dialogs = g_list_prepend(dialogs, d);
  int response = ready ? gtk_dialog_run(GTK_DIALOG(d)) : GTK_RESPONSE_CANCEL;
  dialogs = g_list_remove(dialogs, d);
  return response;
}
static gboolean confirm(Widget *parent, const char *question, const char *detail) {
  Widget *d = gtk_message_dialog_new(GTK_WINDOW(parent), GTK_DIALOG_MODAL,
                                     GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL,
                                     "%s", question);
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
  gboolean ok = run_dialog(d) == GTK_RESPONSE_OK && ready;
  gtk_widget_destroy(d);
  return ok;
}
static void create(Widget *w, void *kind) {
  if (!ready)
    return;
  gboolean bot = !strcmp(kind, "new");
  Widget *d = dialog(bot ? "New bot" : "New side thread", "Create");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *name = gtk_entry_new(), *role = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(name), bot ? "Name" : "Thread title");
  gtk_entry_set_max_length(GTK_ENTRY(name), 48);
  gtk_entry_set_placeholder_text(GTK_ENTRY(role), "Role and instructions");
  add(v, name, 0);
  if (bot)
    add(v, role, 0);
  else
    gtk_widget_destroy(role);
  gtk_widget_show_all(d);
  if (run_dialog(d) == GTK_RESPONSE_OK)
    submit(kind, selected, gtk_entry_get_text(GTK_ENTRY(name)), "role",
           bot ? gtk_entry_get_text(GTK_ENTRY(role)) : "");
  gtk_widget_destroy(d);
}
static Widget *wrapped(const char *text, const char *css, int width) {
  Widget *w = label(text, css);
  gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(w), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(w), width);
  gtk_label_set_xalign(GTK_LABEL(w), 0);
  return w;
}
static Widget *detail_scroll(Widget *child, int height) {
  Widget *w = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(w), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(w), height);
  gtk_container_add(GTK_CONTAINER(w), child);
  return w;
}
static void free_memory(gpointer data) {
  Memory *m = data;
  g_free(m->text);
  g_free(m);
}
static void forget(Widget *w, gpointer unused) {
  guint owner = selected;
  uint64_t id = *(uint64_t *)g_object_get_data(G_OBJECT(w), "memory-id");
  if (owner_active || pending_settings ||
      !confirm(memory_dialog, "Forget this memory?",
               "The bot will need a fresh provider session for affected "
               "conversations. Their history stays visible in Bloody."))
    return;
  if (owner_active || pending_settings)
    return;
  struct json_object *o = request("forget", owner, "");
  json_object_object_add(o, "id", json_object_new_uint64(id));
  send_request(o);
}
static void fill_memory(void) {
  clear(memory_list);
  if (!memories->len)
    add(memory_list, wrapped("No saved memories.", "muted", 45), 0);
  if (owner_active || pending_settings)
    add(memory_list,
        wrapped("Finish active work before forgetting a memory.", "muted", 45), 0);
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 6);
    Widget *lines = box(GTK_ORIENTATION_VERTICAL, 4);
    Widget *text = wrapped(m->text, "memory-text", 45);
    gtk_label_set_selectable(GTK_LABEL(text), TRUE);
    add(lines, text, 1);
    if (m->always)
      add(lines, wrapped("Used in every conversation", "muted", 45), 0);
    add(row, lines, 1);
    Widget *remove = button("Forget", G_CALLBACK(forget), NULL);
    uint64_t *id = g_new(uint64_t, 1);
    *id = m->id;
    g_object_set_data_full(G_OBJECT(remove), "memory-id", id, g_free);
    gtk_widget_set_valign(remove, GTK_ALIGN_START);
    gtk_widget_set_sensitive(remove, !owner_active && !pending_settings);
    add(row, remove, 0);
    add(memory_list, row, 0);
  }
  gtk_widget_show_all(memory_list);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(memory_dialog), GTK_RESPONSE_APPLY,
                                    memories->len < 64 - memory_reserved);
}
static void edit_memory(GtkTextBuffer *buffer, Widget *d) {
  g_autofree char *text = buffer_text(buffer);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    strlen(text) <= 2000 && has_text(text));
}
static void remember(void) {
  Widget *d = dialog("Add memory", "Save");
  gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(memory_dialog));
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *text = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
  accessible_name(text, "Memory");
  Widget *scroll = detail_scroll(text, 140);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 80);
  add(v, scroll, 0);
  add(v, wrapped("Up to 2,000 bytes.", "muted", 42), 0);
  Widget *always = gtk_check_button_new_with_label("Use in every conversation");
  guint pinned = 0;
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    if (m->always)
      pinned++;
  }
  gtk_widget_set_sensitive(always, pinned < 4 - memory_reserved);
  add(v, always, 0);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
  g_signal_connect(buffer, "changed", G_CALLBACK(edit_memory), d);
  edit_memory(buffer, d);
  gtk_widget_show_all(d);
  gtk_widget_grab_focus(text);
  if (run_dialog(d) == GTK_RESPONSE_OK) {
    g_autofree char *memory = buffer_text(buffer);
    struct json_object *o = request("remember", selected, memory);
    json_object_object_add(o, "always",
                           json_object_new_boolean(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(always))));
    send_request(o);
  }
  gtk_widget_destroy(d);
}
static void show_memory(void) {
  memory_dialog = gtk_dialog_new_with_buttons(
      "Memory", GTK_WINDOW(window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "Add memory", GTK_RESPONSE_APPLY, "Done", GTK_RESPONSE_CLOSE, NULL);
  gtk_window_set_default_size(GTK_WINDOW(memory_dialog), 460, -1);
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(memory_dialog));
  gtk_container_set_border_width(GTK_CONTAINER(v), 20);
  memory_list = box(GTK_ORIENTATION_VERTICAL, 10);
  add(v, detail_scroll(memory_list, 420), 1);
  fill_memory();
  gtk_widget_show_all(memory_dialog);
  while (run_dialog(memory_dialog) == GTK_RESPONSE_APPLY && ready)
    remember();
  gtk_widget_destroy(memory_dialog);
  memory_dialog = NULL;
  memory_list = NULL;
}
static void settings(Widget *w, void *data) {
  if (!ready)
    return;
  Widget *d = dialog("Bot settings", "Save");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  add(v, wrapped(connection, "title", 45), 0);
  if (*account)
    add(v, wrapped(account, "muted", 45), 0);
  gtk_dialog_add_button(GTK_DIALOG(d), "Memory", GTK_RESPONSE_HELP);
  gtk_dialog_add_button(GTK_DIALOG(d), "Reconnect Codex", GTK_RESPONSE_APPLY);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_APPLY, reconnect_available);
  Widget *choice = gtk_combo_box_text_new(), *access = gtk_combo_box_text_new();
  accessible_name(choice, "Model");
  accessible_name(access, "Permissions");
  for (guint i = 0; i < models->len; i++) {
    char *s = g_ptr_array_index(models, i);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), s);
    if (!strcmp(model, s))
      gtk_combo_box_set_active(GTK_COMBO_BOX(choice), i);
  }
  if (gtk_combo_box_get_active(GTK_COMBO_BOX(choice)) == -1 && *model) {
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), model);
    gtk_combo_box_set_active(GTK_COMBO_BOX(choice), models->len);
  }
  const char *modes[] = {"AskMe", "ApproveForMe", "FullAccess"};
  for (guint i = 0; i < G_N_ELEMENTS(modes); i++)
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(access), modes[i], permission_names[i]);
  gtk_combo_box_set_active(GTK_COMBO_BOX(access), mode);
  add(v, wrapped("Model", "muted", 45), 0);
  add(v, choice, 0);
  add(v, wrapped("Permissions", "muted", 45), 0);
  add(v, access, 0);
  if (pending_settings) {
    g_autofree char *pending = g_strdup_printf(
        "Waiting to apply %s with %s while active conversations stop.",
        pending_model, permission_names[pending_mode]);
    add(v, wrapped(pending, "muted", 45), 0);
  } else if (owner_active) {
    add(v, wrapped("Changing these settings will interrupt active work for this bot.",
                   "muted", 45), 0);
  }
  gtk_widget_set_sensitive(choice, models->len && !pending_settings);
  gtk_widget_set_sensitive(access, models->len && !pending_settings);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    models->len && !pending_settings);
  gtk_widget_show_all(d);
  int response = run_dialog(d);
  if (response == GTK_RESPONSE_APPLY && reconnect_available) {
    gboolean ok = !workspace_active || confirm(
        d, "Reconnect Codex and interrupt active work?",
        "All active conversations will be interrupted. Check their last actions before retrying.");
    if (ok && reconnect_available)
      submit("reconnect", 0, "", NULL, NULL);
  }
  if (response == GTK_RESPONSE_OK && !pending_settings) {
    g_autofree char *chosen =
        gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(choice));
    gint picked_mode = gtk_combo_box_get_active(GTK_COMBO_BOX(access));
    gboolean ok = chosen && picked_mode >= 0 &&
                  g_ptr_array_find_with_equal_func(models, chosen, g_str_equal, NULL) &&
                  (strcmp(model, chosen) || mode != (guint)picked_mode);
    if (ok && mode != (guint)picked_mode && picked_mode == 2)
      ok = confirm(d, "Enable Full access?",
                   "Codex can run commands outside the workspace without sandbox protection.");
    if (ok && owner_active)
      ok = confirm(d, "Change settings and interrupt active work?",
                   "Active main and side conversations for this bot will stop. "
                   "Check their last actions before continuing.");
    else if (ok && has_session)
      ok = confirm(d, "Change execution settings?",
                   "Conversations that have used Codex will need a fresh provider "
                   "session. Their history stays visible in Bloody.");
    if (ok && !pending_settings)
      submit("settings", selected, chosen, "mode", modes[picked_mode]);
  }
  gtk_widget_destroy(d);
  if (response == GTK_RESPONSE_HELP && ready)
    show_memory();
}
static void recover(Widget *w, Panel *p) {
  const char *title = p->retry ? "Continue the last task in a fresh provider session?"
                               : "Start a fresh provider session?";
  const char *detail = p->retry
      ? "Check the previous attempt for side effects first. Bloody will retry your last message."
      : "Your next message starts a fresh session. Conversation history stays visible in Bloody.";
  if (confirm(window, title, detail) && submit("fresh", p->index, "", NULL, NULL))
    gtk_widget_set_sensitive(p->recover, FALSE);
}
static void scroll_bounds(GtkAdjustment *a, Panel *p) {
  if (!p->chat)
    return;
  double bottom = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
  p->adjusting = TRUE;
  gtk_adjustment_set_value(a, p->chat->follows ? bottom : p->chat->scroll);
  p->adjusting = FALSE;
}
static void scroll_position(GtkAdjustment *a, Panel *p) {
  if (!p->chat || p->adjusting)
    return;
  double bottom = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
  p->chat->scroll = gtk_adjustment_get_value(a);
  p->chat->follows = bottom - p->chat->scroll <= 24;
}
static void report(Widget *w, void *unused) {
  submit("report", side, "", NULL, NULL);
}
static void limit_width(Widget *w, GtkAllocation *area, Panel *p) {
  int margin = MAX(0, (area->width - 760) / 2);
  if (gtk_widget_get_margin_start(p->scroll) == margin)
    return;
  gtk_widget_set_margin_start(p->scroll, margin);
  gtk_widget_set_margin_end(p->scroll, margin);
  gtk_widget_set_margin_start(p->composer, margin);
  gtk_widget_set_margin_end(p->composer, margin);
}
static void panel(Panel *p, gboolean second) {
  p->bubbles = g_ptr_array_new();
  p->box = box(GTK_ORIENTATION_VERTICAL, 8);
  style(p->box, "pane");
  Widget *bar = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *navigation = button(second ? "Close" : "☰",
                              second ? G_CALLBACK(switch_side) : G_CALLBACK(toggle), NULL);
  if (!second)
    accessible_name(navigation, "Show or hide sidebar");
  add(bar, navigation, 0);
  p->title = label("Bloody", "title");
  gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_END);
  Widget *profile = box(GTK_ORIENTATION_VERTICAL, 4);
  p->avatar = label("B", "avatar");
  gtk_widget_set_halign(p->avatar, GTK_ALIGN_CENTER);
  add(profile, p->avatar, 0);
  add(profile, p->title, 0);
  gtk_box_set_center_widget(GTK_BOX(bar), profile);
  if (!second)
    gtk_box_pack_end(GTK_BOX(bar), button("＋ Thread", G_CALLBACK(create), "side"), FALSE, FALSE, 0);
  else {
    p->share = button("Share result", G_CALLBACK(report), NULL);
    gtk_box_pack_end(GTK_BOX(bar), p->share, FALSE, FALSE, 0);
  }
  add(p->box, bar, 0);
  p->role = label("", "muted");
  gtk_label_set_ellipsize(GTK_LABEL(p->role), PANGO_ELLIPSIZE_END);
  add(p->box, p->role, 0);
  if (!second) {
    threads = box(GTK_ORIENTATION_HORIZONTAL, 4);
    Widget *sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_container_add(GTK_CONTAINER(sc), threads);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
    add(p->box, sc, 0);
  }
  p->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  p->list = box(GTK_ORIENTATION_VERTICAL, 6);
  style(p->list, "messages");
  gtk_container_add(GTK_CONTAINER(p->scroll), p->list);
  add(p->box, p->scroll, 1);
  GtkAdjustment *vertical =
      gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll));
  g_signal_connect(vertical, "changed", G_CALLBACK(scroll_bounds), p);
  g_signal_connect(vertical, "value-changed", G_CALLBACK(scroll_position), p);
  p->activity = gtk_expander_new(NULL);
  Widget *activity_title = label("Recent activity", "muted");
  gtk_widget_show(activity_title);
  gtk_expander_set_label_widget(GTK_EXPANDER(p->activity), activity_title);
  p->tool = wrapped("", "muted", 55);
  gtk_label_set_selectable(GTK_LABEL(p->tool), TRUE);
  gtk_container_add(GTK_CONTAINER(p->activity), detail_scroll(p->tool, 120));
  add(p->box, p->activity, 0);
  p->status = wrapped("", "muted", 58);
  gtk_label_set_selectable(GTK_LABEL(p->status), TRUE);
  add(p->box, p->status, 0);
  p->recover = button("Continue with a fresh session", G_CALLBACK(recover), p);
  gtk_widget_set_halign(p->recover, GTK_ALIGN_START);
  add(p->box, p->recover, 0);
  p->approval = box(GTK_ORIENTATION_VERTICAL, 5);
  add(p->approval, label("Approval requested", "title"), 0);
  p->action = wrapped("", "muted", 58);
  gtk_label_set_selectable(GTK_LABEL(p->action), TRUE);
  add(p->approval, detail_scroll(p->action, 120), 0);
  Widget *buttons = box(GTK_ORIENTATION_HORIZONTAL, 6);
  Widget *decline = button("Decline", G_CALLBACK(on_decision), p);
  Widget *allow = button("Allow once", G_CALLBACK(on_decision), p);
  g_object_set_data(G_OBJECT(decline), "answer", "decline");
  g_object_set_data(G_OBJECT(allow), "answer", "accept");
  add(buttons, decline, 1);
  add(buttons, allow, 1);
  add(p->approval, buttons, 0);
  add(p->box, p->approval, 0);
  Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 6);
  style(row, "composer");
  p->entry = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(p->entry), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(p->entry), FALSE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(p->entry), 12);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(p->entry), 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(p->entry), 6);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(p->entry), 6);
  g_signal_connect(p->entry, "key-press-event", G_CALLBACK(composer_key), p);
  p->entry_scroll = detail_scroll(p->entry, 136);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->entry_scroll), 34);
  Widget *overlay = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(overlay), p->entry_scroll);
  p->placeholder = label("Message Bloody…", "muted");
  gtk_widget_set_halign(p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_valign(p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_margin_start(p->placeholder, 12);
  gtk_widget_set_margin_top(p->placeholder, 6);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->placeholder);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), p->placeholder, TRUE);
  p->send = button("↑", G_CALLBACK(composer_action), p);
  style(p->send, "send");
  gtk_widget_set_valign(p->send, GTK_ALIGN_END);
  accessible_name(p->send, "Send message");
  gtk_widget_set_tooltip_text(p->send, "Send message (Enter)");
  add(row, overlay, 1);
  add(row, p->send, 0);
  add(p->box, row, 0);
  p->composer = row;
  g_signal_connect(p->box, "size-allocate", G_CALLBACK(limit_width), p);
}
static Conversation *conversation(guint i) {
  gpointer key = GUINT_TO_POINTER(i + 1);
  Conversation *chat = g_hash_table_lookup(conversations, key);
  if (!chat) {
    chat = g_new0(Conversation, 1);
    chat->draft = gtk_text_buffer_new(NULL);
    chat->follows = TRUE;
    g_signal_connect(chat->draft, "changed", G_CALLBACK(draft_changed), NULL);
    g_signal_connect(chat->draft, "insert-text", G_CALLBACK(limit_draft), NULL);
    g_hash_table_insert(conversations, key, chat);
  }
  return chat;
}
void window_begin(const char *user, size_t n, const char *status, size_t sn,
                  const char *email, size_t en, uint64_t reserved) {
  ready = TRUE;
  set_notice("");
  replace(&account, email, en);
  replace(&connection, status, sn);
  set(identity, n ? user : "Profile", n ? n : 7);
  if (memory_reserved != reserved)
    memory_changed = TRUE;
  memory_reserved = reserved;
  if (rendered_selected != selected) {
    clear(threads);
    g_ptr_array_set_size(side_buttons, 0);
    rendered_selected = selected;
    memory_changed = TRUE;
  }
  bot_count = 0;
  side_count = 0;
  memory_count = 0;
  workspace_active = FALSE;
  GHashTableIter it;
  gpointer value;
  g_hash_table_iter_init(&it, conversations);
  while (g_hash_table_iter_next(&it, NULL, &value))
    ((Conversation *)value)->unread_in_sides = 0;
  g_ptr_array_set_size(models, 0);
}
void window_observe(uint64_t index, uint64_t parent, uint64_t replies,
                    uint64_t messages, const char *last_sent, size_t length,
                    bool visible, bool busy) {
  Conversation *chat = conversation(index);
  if (chat->seen && replies > chat->replies)
    chat->unread += replies - chat->replies;
  if (visible)
    chat->unread = 0;
  chat->seen = TRUE;
  chat->replies = replies;
  if (parent)
    conversation(parent - 1)->unread_in_sides += chat->unread;
  if (busy)
    workspace_active = TRUE;
  if (chat->pending && messages > chat->messages) {
    g_autofree char *expected = g_strdup(chat->pending);
    if (same(g_strstrip(expected), last_sent, length)) {
      g_autofree char *draft = buffer_text(chat->draft);
      if (!strcmp(draft, chat->pending))
        gtk_text_buffer_set_text(chat->draft, "", 0);
      g_source_remove(chat->pending_timeout);
      pending_expired(chat);
    }
  }
  chat->messages = messages;
}
void window_bot(uint64_t i, const char *name, size_t n, bool busy,
                bool active) {
  guint slot = bot_count++;
  BotButton *item;
  if (slot < bot_buttons->len) {
    item = g_ptr_array_index(bot_buttons, slot);
  } else {
    item = g_new0(BotButton, 1);
    item->button = gtk_button_new();
    Widget *column = box(GTK_ORIENTATION_VERTICAL, 5);
    item->avatar = label("", "avatar");
    style(item->avatar, i == 0       ? "big"
                        : i % 3 == 1 ? "violet"
                        : i % 3 == 2 ? "mint"
                                     : "amber");
    gtk_widget_set_halign(item->avatar, GTK_ALIGN_CENTER);
    add(column, item->avatar, 0);
    item->name = label("", "name");
    gtk_label_set_max_width_chars(GTK_LABEL(item->name), 8);
    gtk_label_set_ellipsize(GTK_LABEL(item->name), PANGO_ELLIPSIZE_END);
    Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    item->unread = label("", "unread");
    add(row, item->name, 0);
    add(row, item->unread, 0);
    add(column, row, 0);
    gtk_container_add(GTK_CONTAINER(item->button), column);
    g_signal_connect(item->button, "clicked", G_CALLBACK(switch_bot), GUINT_TO_POINTER(i));
    if (i == 0)
      add(chief, item->button, 0);
    else
      gtk_grid_attach(GTK_GRID(grid), item->button, (slot - 1) % 2, (slot - 1) / 2, 1, 1);
    g_ptr_array_add(bot_buttons, item);
    gtk_widget_show_all(item->button);
  }
  GtkStyleContext *context = gtk_widget_get_style_context(item->button);
  if (active)
    gtk_style_context_add_class(context, "selected");
  else
    gtk_style_context_remove_class(context, "selected");
  g_autofree char *title = g_strndup(name, n);
  g_autofree char *initial = n ? g_utf8_substring(title, 0, 1) : g_strdup("");
  set(item->avatar, initial, strlen(initial));
  g_autofree char *display = g_strdup_printf("%s%s", busy ? "• " : "", title);
  set(item->name, display, strlen(display));
  Conversation *chat = conversation(i);
  guint64 unread = chat->unread + chat->unread_in_sides;
  g_autofree char *badge = unread > 9 ? g_strdup("9+") : g_strdup_printf("%" G_GUINT64_FORMAT, unread);
  set(item->unread, badge, strlen(badge));
  gtk_widget_set_visible(item->unread, unread > 0);
  g_autofree char *hint = unread ? g_strdup_printf("%s%s, %" G_GUINT64_FORMAT " unread",
                                                title, busy ? ", working" : "", unread)
                                 : g_strdup_printf("%s%s", title, busy ? ", working" : "");
  accessible_name(item->button, hint);
  gtk_widget_set_tooltip_text(item->button, hint);
}
void window_side(uint64_t i, const char *name, size_t n, bool busy) {
  guint slot = side_count++;
  Widget *b;
  if (slot < side_buttons->len) {
    b = g_ptr_array_index(side_buttons, slot);
  } else {
    b = button("", G_CALLBACK(switch_side), GUINT_TO_POINTER(i));
    add(threads, b, 0);
    gtk_widget_show(b);
    g_ptr_array_add(side_buttons, b);
  }
  guint64 unread = conversation(i)->unread;
  g_autofree char *title = unread
      ? g_strdup_printf("%s%.*s · %" G_GUINT64_FORMAT " unread", busy ? "• " : "↳ ", (int)n, name, unread)
      : g_strdup_printf("%s%.*s", busy ? "• " : "↳ ", (int)n, name);
  set_button(b, title);
  if (side == i)
    style(b, "selected");
  else
    gtk_style_context_remove_class(gtk_widget_get_style_context(b), "selected");
}
void window_model(const char *name, size_t n) {
  g_ptr_array_add(models, g_strndup(name, n));
}
void window_settings(const char *name, size_t n, uint64_t value, bool busy,
                     bool needs_session, bool pending, const char *next,
                     size_t next_size, uint64_t next_mode) {
  replace(&model, name, n);
  mode = value;
  if (owner_active != busy || pending_settings != pending)
    memory_changed = TRUE;
  owner_active = busy;
  has_session = needs_session;
  pending_settings = pending;
  replace(&pending_model, next, next_size);
  pending_mode = next_mode;
  set_button(settings_button, pending ? "Settings · Pending" : n ? "Settings" : "Choose model");
}
void window_memory(uint64_t id, const char *text, size_t n, bool always) {
  guint slot = memory_count++;
  Memory *m;
  if (slot < memories->len) {
    m = g_ptr_array_index(memories, slot);
  } else {
    m = g_new0(Memory, 1);
    g_ptr_array_add(memories, m);
  }
  if (m->id != id || m->always != always || !same(m->text, text, n)) {
    m->id = id;
    m->always = always;
    replace(&m->text, text, n);
    memory_changed = TRUE;
  }
}
void window_panel(bool second, uint64_t i, const char *name, size_t n,
                  const char *role, size_t r, bool enabled, bool busy,
                  bool stopping, bool can_share) {
  Panel *p = current = &panels[second];
  if (!p->chat || p->index != i) {
    p->chat = conversation(i);
    p->index = i;
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(p->entry), p->chat->draft);
    clear(p->list);
    g_ptr_array_set_size(p->bubbles, 0);
    gtk_expander_set_expanded(GTK_EXPANDER(p->activity), FALSE);
    scroll_bounds(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll)), p);
  }
  p->rendered = 0;
  p->enabled = enabled;
  p->busy = busy;
  p->stopping = stopping;
  if (p->share)
    gtk_widget_set_sensitive(p->share, can_share);
  set(p->title, name, n);
  g_autofree char *initial = n
      ? g_utf8_substring(gtk_label_get_text(GTK_LABEL(p->title)), 0, 1)
      : g_strdup("");
  set(p->avatar, initial, strlen(initial));
  set(p->role, role, r);
  g_autofree char *placeholder = g_strdup_printf("Message %.*s…", (int)n, name);
  set(p->placeholder, placeholder, strlen(placeholder));
  accessible_name(p->entry, placeholder);
  update_composer(p);
  set_button(p->send, stopping ? "…" : busy ? "■" : "↑");
  accessible_name(p->send, stopping ? "Stopping" : busy ? "Stop work" : "Send message");
  gtk_widget_set_tooltip_text(p->send, stopping ? "Stopping" : busy ? "Stop work" : "Send (Enter), new line (Shift+Enter)");
}
void window_message(bool mine, const char *s, size_t n) {
  Panel *p = current;
  guint slot = p->rendered++;
  Widget *l;
  if (slot < p->bubbles->len) {
    l = g_ptr_array_index(p->bubbles, slot);
  } else {
    l = label("", mine ? "mine" : "theirs");
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    add(p->list, l, 0);
    gtk_widget_show(l);
    g_ptr_array_add(p->bubbles, l);
  }
  set(l, s, n);
  GtkStyleContext *context = gtk_widget_get_style_context(l);
  if (!gtk_style_context_has_class(context, mine ? "mine" : "theirs")) {
    gtk_style_context_remove_class(context, mine ? "theirs" : "mine");
    style(l, mine ? "mine" : "theirs");
  }
  gtk_label_set_max_width_chars(GTK_LABEL(l), side ? 32 : 60);
  gtk_widget_set_halign(l, mine ? GTK_ALIGN_END : GTK_ALIGN_START);
}
void window_activity(const char *activity, size_t n, const char *status,
                     size_t sn, const char *work_state, size_t wn,
                     const char *token, size_t tn, const char *action,
                     size_t an, bool can_answer, bool fresh, bool can_recover, bool retry) {
  Panel *p = current;
  while (p->bubbles->len > p->rendered)
    gtk_widget_destroy(g_ptr_array_remove_index(p->bubbles, p->bubbles->len - 1));
  set(p->tool, activity, n);
  gtk_widget_set_visible(p->activity, n > 0);
  if (wn) {
    g_autofree char *title = g_strndup(work_state, wn);
    title[0] = g_ascii_toupper(title[0]);
    gboolean working = same("running", work_state, wn) && same("Working…", status, sn);
    g_autofree char *display = sn && !working
        ? g_strdup_printf("%s · %.*s", title, (int)sn, status) : g_strdup(title);
    set(p->status, display, strlen(display));
  } else {
    set(p->status, status, sn);
  }
  gtk_widget_set_visible(p->status, sn || wn);
  if (!same(p->token, token, tn))
    p->answered = FALSE;
  gtk_widget_set_sensitive(p->approval, can_answer && !p->answered);
  replace(&p->token, token, tn);
  set(p->action, action, an);
  gtk_widget_set_visible(p->approval, tn > 0);
  p->retry = retry;
  gtk_widget_set_sensitive(p->recover, can_recover);
  gtk_widget_set_visible(p->recover, fresh);
}
void window_end(bool second_visible, bool can_reconnect) {
  while (memories->len > memory_count) {
    g_ptr_array_remove_index(memories, memories->len - 1);
    memory_changed = TRUE;
  }
  if (memory_dialog && memory_changed)
    fill_memory();
  memory_changed = FALSE;
  reconnect_available = !workspace_active || can_reconnect;
  has_side = second_visible;
  gtk_widget_set_visible(panels[1].box, has_side);
  update_sidebar();
}
static gboolean poll_state(gpointer unused) {
  char buf[65536];
  ssize_t n;
  while ((n = recv(fd, buf, sizeof buf, MSG_DONTWAIT)) > 0)
    g_string_append_len(incoming, buf, n);
  gboolean disconnected = n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
  char *e;
  gboolean changed = FALSE;
  while ((e = memchr(incoming->str, '\n', incoming->len))) {
    size_t len = e - incoming->str;
    if (!state || strlen(state) != len || memcmp(state, incoming->str, len)) {
      replace(&state, incoming->str, len);
      changed = TRUE;
    }
    g_string_erase(incoming, 0, len + 1);
  }
  if (changed)
    redraw();
  if (disconnected) {
    close(fd);
    fd = -1;
    suspend("Lost the local service connection. Reopen Bloody to reconnect.");
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}
static int connect_service(void) {
  g_autofree char *path =
      g_build_filename(g_get_user_data_dir(), "bloody", "service.sock", NULL);
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  if (g_strlcpy(addr.sun_path, path, sizeof addr.sun_path) >=
      sizeof addr.sun_path)
    return -1;
  for (int j = 0; j < 100; j++) {
    int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (!connect(sock, (void *)&addr, sizeof addr))
      return sock;
    close(sock);
    if (!j) {
      g_autofree char *self = g_file_read_link("/proc/self/exe", NULL);
      g_autofree char *base = g_path_get_dirname(self);
      g_autofree char *daemon = g_build_filename(base, "bloodyd", NULL);
      char *args[] = {daemon, NULL};
      if (!g_spawn_async(NULL, args, NULL,
                         G_SPAWN_STDOUT_TO_DEV_NULL |
                             G_SPAWN_STDERR_TO_DEV_NULL,
                         NULL, NULL, NULL, NULL))
        return -1;
    }
    g_usleep(30000);
  }
  return -1;
}
int main(int argc, char **argv) {
  signal(SIGPIPE, SIG_IGN);
  gtk_init(&argc, &argv);
  fd = connect_service();
  conversations = g_hash_table_new(g_direct_hash, g_direct_equal);
  models = g_ptr_array_new_with_free_func(g_free);
  bot_buttons = g_ptr_array_new_with_free_func(g_free);
  side_buttons = g_ptr_array_new();
  memories = g_ptr_array_new_with_free_func(free_memory);
  connection = g_strdup("Connecting…");
  account = g_strdup("");
  model = g_strdup("");
  incoming = g_string_new(NULL);
  GtkCssProvider *css = gtk_css_provider_new();
  gtk_css_provider_load_from_data(
      css,
      "window {background: @theme_base_color;}"
      ".sidebar {background: alpha(@theme_fg_color,0.045);padding:20px "
      "12px;border-right:1px solid alpha(@theme_fg_color,0.11);}"
      "button "
      "{background:none;border:none;box-shadow:none;border-radius:12px;padding:"
      "7px;color:@theme_fg_color;}"
      "button:hover,button.selected "
      "{background:alpha(#2584fa,0.12);color:#2682f7;}"
      ".title {font-weight:bold;font-size:16px;} .name {font-size:13px;}"
      ".unread {font-size:10px;font-weight:bold;border-radius:8px;padding:0 4px;"
      "color:white;background:#1375eb;}"
      ".muted {color:alpha(@theme_fg_color,0.68);font-size:13px;}"
      ".notice {padding:8px 16px;background:alpha(@theme_fg_color,0.08);}"
      ".avatar "
      "{background:#3382ed;color:white;font-size:19px;font-weight:bold;border-"
      "radius:100px;min-width:46px;min-height:46px;}"
      ".big "
      "{min-width:66px;min-height:66px;font-size:30px;background:linear-"
      "gradient(135deg,#62b1fc,#1266ec);}"
      ".violet {background:#8964d8;} .mint {background:#22977f;} .amber "
      "{background:#d38532;}"
      ".pane {padding:16px 22px;} .pane + .pane {border-left:1px solid "
      "alpha(@theme_fg_color,0.12);}"
      ".messages {padding:24px 12px;} .mine,.theirs "
      "{border-radius:17px;padding:10px 15px;}"
      ".mine,button.send {background:#1375eb;color:white;} .theirs "
      "{background:alpha(@theme_fg_color,0.085);}"
      ".composer {padding:5px;border-radius:25px;border:1px solid "
      "alpha(@theme_fg_color,0.18);}"
      ".composer textview,.composer textview text {background:transparent;}"
      "button.send "
      "{border-radius:22px;min-width:22px;min-height:22px;font-weight:bold;"
      "font-size:18px;}"
      "button:disabled {opacity:0.45;}",
      -1, NULL);
  gtk_style_context_add_provider_for_screen(
      gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(window), "Bloody");
  gtk_window_set_default_size(GTK_WINDOW(window), 1080, 740);
  g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
  g_signal_connect(window, "size-allocate", G_CALLBACK(window_resize), NULL);
  Widget *body = box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(window), body);
  service_notice = wrapped("", "notice", 95);
  gtk_label_set_selectable(GTK_LABEL(service_notice), TRUE);
  add(body, service_notice, 0);
  Widget *root = box(GTK_ORIENTATION_HORIZONTAL, 0);
  add(body, root, 1);
  sidebar = box(GTK_ORIENTATION_VERTICAL, 14);
  style(sidebar, "sidebar");
  gtk_widget_set_size_request(sidebar, 184, -1);
  add(root, sidebar, 0);
  chief = box(GTK_ORIENTATION_VERTICAL, 0);
  add(sidebar, chief, 0);
  add(sidebar, button("＋  New Bot", G_CALLBACK(create), "new"), 0);
  grid = gtk_grid_new();
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  Widget *sc = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(sc), grid);
  add(sidebar, sc, 1);
  add(sidebar, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0);
  identity = label("Profile", "title");
  gtk_label_set_ellipsize(GTK_LABEL(identity), PANGO_ELLIPSIZE_END);
  add(sidebar, identity, 0);
  settings_button = button("Settings", G_CALLBACK(settings), NULL);
  add(sidebar, settings_button, 0);
  Widget *views = box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous(GTK_BOX(views), TRUE);
  add(root, views, 1);
  for (int i = 0; i < 2; i++) {
    panel(&panels[i], i);
    add(views, panels[i].box, 1);
  }
  gtk_widget_show_all(window);
  set_notice(fd >= 0 ? "Connecting to the local service…" :
                       "Could not reach the local service. Reopen Bloody to reconnect.");
  gtk_widget_hide(panels[1].box);
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++) {
    gtk_widget_hide(panels[i].approval);
    gtk_widget_hide(panels[i].activity);
    gtk_widget_hide(panels[i].status);
    gtk_widget_hide(panels[i].recover);
    update_composer(&panels[i]);
  }
  gtk_widget_grab_focus(panels[0].entry);
  if (fd >= 0)
    g_timeout_add(60, poll_state, NULL);
  gtk_main();
  return 0;
}
