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
  Widget *box, *title, *list, *scroll, *entry, *entry_scroll, *placeholder,
      *send, *status_row, *spinner, *status, *activity, *detail, *tool,
      *approval, *action, *dock, *avatar, *recover, *choose, *share;
  GPtrArray *bubbles;
  Conversation *chat;
  guint index, rendered, align_id;
  int width;
  gboolean mine, busy, enabled, stopping, retry, adjusting, answered;
  char *token;
} Panel;
typedef struct {
  Widget *button, *name, *spinner, *unread;
} Row;
typedef struct {
  uint64_t id;
  char *text;
  gboolean always;
} Memory;

static Panel panels[2], *current;
static Widget *window, *sidebar, *views, *bots, *threads, *thread_list,
    *service_notice;
static guint selected, side, rendered_selected, side_count, bot_count,
    memory_count, memory_reserved;
static GPtrArray *models, *bot_rows, *side_rows, *memories;
static GHashTable *conversations;
static GList *dialogs;
static Widget *memory_list, *memory_dialog, *memory_add;
static char *model, *account, *connection, *state, *pending_model;
static guint mode, pending_mode;
static gboolean ready, owner_active, workspace_active, has_session,
    pending_settings, memory_changed, has_side, reconnect_available, connected;
static enum { SIDEBAR_AUTO, SIDEBAR_OPEN, SIDEBAR_CLOSED } sidebar_choice;
static const char *permission_names[] = {"Ask me", "Approve for me", "Full access"};
static int fd;
static const int NARROW = 640, COLUMN = 720, MEMORY_BYTES = 2000;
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
static Widget *icon_button(const char *icon, const char *name, GCallback cb,
                           void *data) {
  Widget *w = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
  style(w, "icon");
  g_object_set(gtk_widget_get_accessible(w), "accessible-name", name, NULL);
  gtk_widget_set_tooltip_text(w, name);
  g_signal_connect(w, "clicked", cb, data);
  return w;
}
static void set_face(Widget *w, guint bot) {
  static GdkPixbuf *sheet;
  static const int looks[] = {10, 2, 3, 7, 5, 6, 0, 8, 9, 4, 1, 11};
  if (!sheet)
    sheet = gdk_pixbuf_new_from_resource("/bloody/faces.png", NULL);
  if (!sheet)
    return;
  int look = looks[bot ? 1 + (bot - 1) % (G_N_ELEMENTS(looks) - 1) : 0];
  int scale = gtk_widget_get_scale_factor(window);
  g_autoptr(GdkPixbuf) art = gdk_pixbuf_new_subpixbuf(sheet, look * 48, 0, 48, 48);
  g_autoptr(GdkPixbuf) sized =
      gdk_pixbuf_scale_simple(art, 32 * scale, 32 * scale, GDK_INTERP_HYPER);
  cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(sized, scale, NULL);
  gtk_image_set_from_surface(GTK_IMAGE(w), surface);
  cairo_surface_destroy(surface);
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
    gtk_widget_set_sensitive(panels[i].choose, FALSE);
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
static void update_layout(void) {
  int width = gtk_widget_get_allocated_width(window);
  gboolean narrow = width < NARROW;
  gboolean open = sidebar_choice == SIDEBAR_OPEN ||
                  (sidebar_choice == SIDEBAR_AUTO && !narrow &&
                   (!has_side || width > 1180));
  gtk_widget_set_hexpand(sidebar, narrow);
  gtk_widget_set_visible(sidebar, open);
  gtk_widget_set_visible(views, !(narrow && open));
  gtk_widget_set_visible(panels[0].box, !(narrow && has_side));
  gtk_widget_set_visible(panels[1].box, has_side);
  gtk_widget_set_visible(panels[0].avatar, !open);
}
static gboolean layout_later(gpointer unused) {
  update_layout();
  return G_SOURCE_REMOVE;
}
static void window_resize(Widget *w, GtkAllocation *area, gpointer unused) {
  static int width;
  if (width == area->width)
    return;
  width = area->width;
  g_idle_add(layout_later, NULL);
}
static void leave_sidebar(void) {
  if (sidebar_choice == SIDEBAR_OPEN)
    sidebar_choice = SIDEBAR_AUTO;
}
static void switch_bot(Widget *w, void *id) {
  guint next = GPOINTER_TO_UINT(id);
  leave_sidebar();
  if (selected != next || gtk_widget_get_allocated_width(window) < NARROW) {
    selected = next;
    side = 0;
    redraw();
  }
  update_layout();
  gtk_widget_grab_focus(panels[0].entry);
}
static void switch_side(Widget *w, void *id) {
  side = GPOINTER_TO_UINT(id);
  leave_sidebar();
  redraw();
  update_layout();
  gtk_widget_grab_focus(panels[side != 0].entry);
}
static void toggle(Widget *w, void *data) {
  sidebar_choice = gtk_widget_get_visible(sidebar) ? SIDEBAR_CLOSED : SIDEBAR_OPEN;
  update_layout();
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
static int dialog_width(void) {
  return MIN(400, gtk_widget_get_allocated_width(window) - 32);
}
static Widget *dialog(const char *title, const char *cancel, const char *ok) {
  Widget *d = gtk_dialog_new_with_buttons(
      title, GTK_WINDOW(window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT | GTK_DIALOG_USE_HEADER_BAR,
      NULL, NULL);
  if (cancel)
    gtk_dialog_add_button(GTK_DIALOG(d), cancel, GTK_RESPONSE_CANCEL);
  style(gtk_dialog_add_button(GTK_DIALOG(d), ok, GTK_RESPONSE_OK), "primary");
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
  gtk_header_bar_set_show_close_button(
      GTK_HEADER_BAR(gtk_dialog_get_header_bar(GTK_DIALOG(d))), FALSE);
  gtk_window_set_default_size(
      GTK_WINDOW(d), dialog_width(), -1);
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  gtk_container_set_border_width(GTK_CONTAINER(v), 16);
  gtk_box_set_spacing(GTK_BOX(v), 12);
  return d;
}
static int run_dialog(Widget *d) {
  dialogs = g_list_prepend(dialogs, d);
  int response = ready ? gtk_dialog_run(GTK_DIALOG(d)) : GTK_RESPONSE_CANCEL;
  dialogs = g_list_remove(dialogs, d);
  return response;
}
static Widget *wrapped(const char *text, const char *css, int width) {
  Widget *w = label(text, css);
  gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(w), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(w), width);
  gtk_label_set_xalign(GTK_LABEL(w), 0);
  return w;
}
static gboolean confirm(Widget *parent, const char *question, const char *detail,
                        const char *verb) {
  Widget *d = gtk_dialog_new_with_buttons(
      "Bloody", GTK_WINDOW(parent),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, NULL, NULL);
  gtk_container_set_border_width(GTK_CONTAINER(d), 16);
  style(gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL), "filled");
  style(gtk_dialog_add_button(GTK_DIALOG(d), verb, GTK_RESPONSE_OK), "primary");
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  gtk_box_set_spacing(GTK_BOX(v), 8);
  add(v, wrapped(question, "title", 40), 0);
  add(v, wrapped(detail, "label", 40), 0);
  gtk_widget_show_all(d);
  gboolean ok = run_dialog(d) == GTK_RESPONSE_OK && ready;
  gtk_widget_destroy(d);
  return ok;
}
static Widget *field(Widget *parent, const char *text) {
  Widget *column = box(GTK_ORIENTATION_VERTICAL, 4);
  Widget *name = label(text, "label"), *entry = gtk_entry_new();
  gtk_label_set_xalign(GTK_LABEL(name), 0);
  gtk_label_set_mnemonic_widget(GTK_LABEL(name), entry);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  add(column, name, 0);
  add(column, entry, 0);
  add(parent, column, 0);
  return entry;
}
static void setting(Widget *parent, const char *text, Widget *control) {
  Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 16);
  Widget *name = label(text, "label");
  gtk_label_set_xalign(GTK_LABEL(name), 0);
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  gtk_label_set_mnemonic_widget(GTK_LABEL(name), control);
  add(row, name, 1);
  add(row, control, 0);
  add(parent, row, 0);
}
static void respond(Widget *w, gpointer response) {
  gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(w)), GPOINTER_TO_INT(response));
}
static void name_changed(GtkEditable *entry, Widget *d) {
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    has_text(gtk_entry_get_text(GTK_ENTRY(entry))));
}
static void create(Widget *w, void *kind) {
  if (!ready)
    return;
  gboolean bot = !strcmp(kind, "new");
  Widget *d = dialog(bot ? "New bot" : "New thread", "Cancel", "Create");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *name = field(v, "Name");
  Widget *role = bot ? field(v, "Instructions") : NULL;
  gtk_entry_set_max_length(GTK_ENTRY(name), 48);
  g_signal_connect(name, "changed", G_CALLBACK(name_changed), d);
  name_changed(GTK_EDITABLE(name), d);
  gtk_widget_show_all(d);
  if (run_dialog(d) == GTK_RESPONSE_OK)
    submit(kind, selected, gtk_entry_get_text(GTK_ENTRY(name)), "role",
           role ? gtk_entry_get_text(GTK_ENTRY(role)) : "");
  gtk_widget_destroy(d);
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
/* Scrolled windows ignore height-for-width, so wrapped text needs its height set. */
static void fit_height(Widget *child, int width, int limit) {
  int height;
  if (width <= 0)
    return;
  gtk_widget_get_preferred_height_for_width(child, width, NULL, &height);
  GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(
      gtk_widget_get_ancestor(child, GTK_TYPE_SCROLLED_WINDOW));
  height = MIN(height, limit);
  gtk_scrolled_window_set_min_content_height(scroll, -1);
  gtk_scrolled_window_set_max_content_height(scroll, height);
  gtk_scrolled_window_set_min_content_height(scroll, height);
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
               "Conversations that used it will need a fresh session.", "Forget"))
    return;
  if (owner_active || pending_settings)
    return;
  struct json_object *o = request("forget", owner, "");
  json_object_object_add(o, "id", json_object_new_uint64(id));
  send_request(o);
}
static void fill_memory(void) {
  clear(memory_list);
  gboolean idle = !owner_active && !pending_settings;
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 8);
    Widget *text = wrapped(m->text, "label", 40);
    gtk_label_set_selectable(GTK_LABEL(text), TRUE);
    gtk_widget_set_can_focus(text, FALSE);
    add(row, text, 1);
    if (m->always) {
      Widget *pin = gtk_image_new_from_icon_name("view-pin-symbolic", GTK_ICON_SIZE_BUTTON);
      gtk_widget_set_tooltip_text(pin, "Used in every conversation");
      accessible_name(pin, "Used in every conversation");
      add(row, pin, 0);
    }
    Widget *remove = icon_button("window-close-symbolic",
                                 idle ? "Forget" : "Finish active work before forgetting",
                                 G_CALLBACK(forget), NULL);
    uint64_t *id = g_new(uint64_t, 1);
    *id = m->id;
    g_object_set_data_full(G_OBJECT(remove), "memory-id", id, g_free);
    gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
    gtk_widget_set_sensitive(remove, idle);
    add(row, remove, 0);
    add(memory_list, row, 0);
  }
  gtk_widget_show_all(memory_list);
  fit_height(memory_list, dialog_width() - 32, 400);
  gtk_widget_set_sensitive(memory_add, memories->len < 64 - memory_reserved);
}
static void limit_memory(GtkTextBuffer *buffer, GtkTextIter *at, gchar *text,
                         gint length, gpointer unused) {
  g_autofree char *old = buffer_text(buffer);
  gint left = MEMORY_BYTES - (gint)strlen(old);
  if (length <= left)
    return;
  g_signal_stop_emission_by_name(buffer, "insert-text");
  const char *end = left > 0 ? g_utf8_find_prev_char(text, text + left + 1) : NULL;
  if (end > text)
    gtk_text_buffer_insert(buffer, at, text, end - text);
}
static void edit_memory(GtkTextBuffer *buffer, Widget *d) {
  g_autofree char *text = buffer_text(buffer);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    strlen(text) <= (size_t)MEMORY_BYTES && has_text(text));
}
static void remember(void) {
  Widget *d = dialog("Add memory", "Cancel", "Save");
  gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(memory_dialog));
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *text = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
  accessible_name(text, "Memory");
  style(text, "field");
  Widget *scroll = detail_scroll(text, 140);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 80);
  add(v, scroll, 0);
  Widget *always = gtk_check_button_new_with_label("Use in every conversation");
  guint pinned = 0;
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    if (m->always)
      pinned++;
  }
  if (pinned < 4 - memory_reserved)
    add(v, always, 0);
  else
    g_object_ref_sink(always);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
  g_signal_connect(buffer, "insert-text", G_CALLBACK(limit_memory), NULL);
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
  if (!gtk_widget_get_parent(always))
    g_object_unref(always);
  gtk_widget_destroy(d);
}
static void show_memory(void) {
  memory_dialog = dialog("Memory", NULL, "Done");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(memory_dialog));
  memory_list = box(GTK_ORIENTATION_VERTICAL, 8);
  memory_add = button("Add memory", G_CALLBACK(respond), GINT_TO_POINTER(GTK_RESPONSE_APPLY));
  style(memory_add, "filled");
  gtk_widget_set_halign(memory_add, GTK_ALIGN_START);
  add(v, detail_scroll(memory_list, 400), 1);
  add(v, memory_add, 0);
  fill_memory();
  gtk_widget_show_all(memory_dialog);
  while (run_dialog(memory_dialog) == GTK_RESPONSE_APPLY && ready)
    remember();
  gtk_widget_destroy(memory_dialog);
  memory_dialog = memory_list = memory_add = NULL;
}
static void reconnect(Widget *parent) {
  gboolean ok = !workspace_active || confirm(
      parent, "Stop all active work and reconnect?",
      "Check what each bot last did before you retry.", "Stop and reconnect");
  if (ok && reconnect_available)
    submit("reconnect", 0, "", NULL, NULL);
}
static void settings(Widget *w, void *data) {
  if (!ready)
    return;
  Widget *d = dialog("Settings", "Cancel", "Save");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *memory = button("Open", G_CALLBACK(respond), GINT_TO_POINTER(GTK_RESPONSE_HELP));
  Widget *renew = button("Reconnect", G_CALLBACK(respond), GINT_TO_POINTER(GTK_RESPONSE_APPLY));
  style(memory, "filled");
  style(renew, "filled");
  gtk_widget_set_sensitive(renew, reconnect_available);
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
  setting(v, "Model", choice);
  setting(v, "Permissions", access);
  g_autofree char *saved = g_strdup_printf("Memory (%u)", memories->len);
  accessible_name(memory, "Open memory");
  setting(v, saved, memory);
  if (!connected)
    add(v, wrapped(connection, "label", 40), 0);
  setting(v, connected && *account ? account : "Codex", renew);
  gtk_widget_set_sensitive(choice, models->len && !pending_settings);
  gtk_widget_set_sensitive(access, models->len && !pending_settings);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    models->len && !pending_settings);
  gtk_widget_show_all(d);
  int response = run_dialog(d);
  if (response == GTK_RESPONSE_APPLY && reconnect_available)
    reconnect(d);
  if (response == GTK_RESPONSE_OK && !pending_settings) {
    g_autofree char *chosen =
        gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(choice));
    gint picked_mode = gtk_combo_box_get_active(GTK_COMBO_BOX(access));
    gboolean ok = chosen && picked_mode >= 0 &&
                  g_ptr_array_find_with_equal_func(models, chosen, g_str_equal, NULL) &&
                  (strcmp(model, chosen) || mode != (guint)picked_mode);
    if (ok && mode != (guint)picked_mode && picked_mode == 2)
      ok = confirm(d, "Enable Full access?",
                   "Codex can run commands outside the workspace, without a sandbox.",
                   "Enable");
    if (ok && owner_active)
      ok = confirm(d, "Stop this bot’s work and change settings?",
                   "Its threads stop too. Check what they last did before you continue.",
                   "Stop and change");
    else if (ok && has_session)
      ok = confirm(d, "Change settings?",
                   "This bot’s conversations will need a fresh session. "
                   "Messages stay.", "Change");
    if (ok && !pending_settings)
      submit("settings", selected, chosen, "mode", modes[picked_mode]);
  }
  gtk_widget_destroy(d);
  if (response == GTK_RESPONSE_HELP && ready)
    show_memory();
}
static void unblock(Widget *w, void *unused) {
  if (connected)
    settings(w, NULL);
  else if (ready)
    reconnect(window);
}
static void recover(Widget *w, Panel *p) {
  const char *title = p->retry ? "Retry your last message in a fresh session?"
                               : "Start a fresh session?";
  const char *detail = p->retry
      ? "First check whether the last attempt already changed anything."
      : "Messages stay.";
  if (confirm(window, title, detail, p->retry ? "Retry" : "Start") &&
      submit("fresh", p->index, "", NULL, NULL))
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
static void fit(Panel *p, Widget *text, int limit) {
  int margin = MAX(16, (gtk_widget_get_allocated_width(p->box) - COLUMN) / 2);
  fit_height(text, gtk_widget_get_allocated_width(p->box) - 2 * margin - 24, limit);
}
static void fit_details(Panel *p) {
  fit(p, p->tool, 120);
  fit(p, p->action, 240);
}
static gboolean align_column(gpointer data) {
  Panel *p = data;
  p->align_id = 0;
  int margin = MAX(16, (gtk_widget_get_allocated_width(p->box) - COLUMN) / 2);
  Widget *column[] = {p->list, p->dock};
  for (guint i = 0; i < G_N_ELEMENTS(column); i++) {
    gtk_widget_set_margin_start(column[i], margin);
    gtk_widget_set_margin_end(column[i], margin);
  }
  fit_details(p);
  return G_SOURCE_REMOVE;
}
static void pane_resize(Widget *w, GtkAllocation *area, Panel *p) {
  if (area->width == p->width)
    return;
  p->width = area->width;
  if (!p->align_id)
    p->align_id = g_idle_add(align_column, p);
}
static void toggle_activity(GtkToggleButton *w, Panel *p) {
  gtk_widget_set_visible(p->detail, gtk_toggle_button_get_active(w));
}
static void panel(Panel *p, gboolean second) {
  p->bubbles = g_ptr_array_new();
  p->box = box(GTK_ORIENTATION_VERTICAL, 0);
  style(p->box, "pane");

  Widget *bar = box(GTK_ORIENTATION_HORIZONTAL, 8);
  style(bar, "header");
  Widget *name = box(GTK_ORIENTATION_HORIZONTAL, 8);
  p->avatar = gtk_image_new();
  gtk_widget_set_no_show_all(p->avatar, second);
  p->title = label("Bloody", "title");
  gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_END);
  add(name, p->avatar, 0);
  add(name, p->title, 0);
  gtk_box_set_center_widget(GTK_BOX(bar), name);
  if (second) {
    add(bar, icon_button("window-close-symbolic", "Close thread", G_CALLBACK(switch_side), NULL), 0);
    p->share = button("Share result", G_CALLBACK(report), NULL);
    gtk_box_pack_end(GTK_BOX(bar), p->share, FALSE, FALSE, 0);
  } else {
    add(bar, icon_button("open-menu-symbolic", "Show or hide bots", G_CALLBACK(toggle), NULL), 0);
    gtk_box_pack_end(GTK_BOX(bar),
                     icon_button("emblem-system-symbolic", "Settings", G_CALLBACK(settings), NULL),
                     FALSE, FALSE, 0);
  }
  add(p->box, bar, 0);

  p->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  p->list = box(GTK_ORIENTATION_VERTICAL, 4);
  style(p->list, "messages");
  gtk_widget_set_valign(p->list, GTK_ALIGN_END);
  gtk_container_add(GTK_CONTAINER(p->scroll), p->list);
  add(p->box, p->scroll, 1);
  GtkAdjustment *vertical =
      gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll));
  g_signal_connect(vertical, "changed", G_CALLBACK(scroll_bounds), p);
  g_signal_connect(vertical, "value-changed", G_CALLBACK(scroll_position), p);

  p->dock = box(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_bottom(p->dock, 16);
  add(p->box, p->dock, 0);

  p->status_row = box(GTK_ORIENTATION_HORIZONTAL, 8);
  p->spinner = gtk_spinner_new();
  p->status = wrapped("", "muted", 60);
  gtk_label_set_selectable(GTK_LABEL(p->status), TRUE);
  p->activity = gtk_toggle_button_new_with_label("Activity");
  g_signal_connect(p->activity, "toggled", G_CALLBACK(toggle_activity), p);
  gtk_widget_set_valign(p->activity, GTK_ALIGN_CENTER);
  add(p->status_row, p->spinner, 0);
  add(p->status_row, p->status, 0);
  gtk_box_pack_end(GTK_BOX(p->status_row), p->activity, FALSE, FALSE, 0);
  add(p->dock, p->status_row, 0);

  p->tool = wrapped("", "command", 60);
  gtk_label_set_selectable(GTK_LABEL(p->tool), TRUE);
  p->detail = box(GTK_ORIENTATION_VERTICAL, 0);
  style(p->detail, "block");
  add(p->detail, detail_scroll(p->tool, 120), 0);
  add(p->dock, p->detail, 0);

  p->recover = button("Continue with a fresh session", G_CALLBACK(recover), p);
  p->choose = button("Choose model", G_CALLBACK(unblock), NULL);
  style(p->recover, "primary");
  style(p->choose, "primary");
  gtk_widget_set_halign(p->recover, GTK_ALIGN_START);
  gtk_widget_set_halign(p->choose, GTK_ALIGN_START);
  add(p->dock, p->recover, 0);
  add(p->dock, p->choose, 0);

  p->approval = box(GTK_ORIENTATION_VERTICAL, 12);
  style(p->approval, "block");
  accessible_name(p->approval, "Approval requested");
  p->action = wrapped("", "command", 60);
  gtk_label_set_selectable(GTK_LABEL(p->action), TRUE);
  add(p->approval, detail_scroll(p->action, 240), 0);
  Widget *buttons = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *decline = button("Decline", G_CALLBACK(on_decision), p);
  Widget *allow = button("Allow once", G_CALLBACK(on_decision), p);
  style(allow, "primary");
  style(decline, "filled");
  g_object_set_data(G_OBJECT(decline), "answer", "decline");
  g_object_set_data(G_OBJECT(allow), "answer", "accept");
  add(buttons, allow, 0);
  add(buttons, decline, 0);
  add(p->approval, buttons, 0);
  add(p->dock, p->approval, 0);

  Widget *composer = box(GTK_ORIENTATION_HORIZONTAL, 4);
  style(composer, "composer");
  p->entry = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(p->entry), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(p->entry), FALSE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(p->entry), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(p->entry), 8);
  g_signal_connect(p->entry, "key-press-event", G_CALLBACK(composer_key), p);
  p->entry_scroll = detail_scroll(p->entry, 136);
  gtk_widget_set_valign(p->entry_scroll, GTK_ALIGN_CENTER);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->entry_scroll), 16);
  Widget *overlay = gtk_overlay_new();
  gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
  gtk_container_add(GTK_CONTAINER(overlay), p->entry_scroll);
  p->placeholder = label("Message Bloody", "placeholder");
  gtk_label_set_ellipsize(GTK_LABEL(p->placeholder), PANGO_ELLIPSIZE_END);
  gtk_widget_set_halign(p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_valign(p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_margin_start(p->placeholder, 8);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->placeholder);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), p->placeholder, TRUE);
  p->send = icon_button("bloody-send-symbolic", "Send message", G_CALLBACK(composer_action), p);
  style(p->send, "primary");
  gtk_widget_set_valign(p->send, GTK_ALIGN_END);
  add(composer, overlay, 1);
  add(composer, p->send, 0);
  add(p->dock, composer, 0);
  g_signal_connect(p->box, "size-allocate", G_CALLBACK(pane_resize), p);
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
                  const char *email, size_t en, uint64_t reserved,
                  bool is_connected) {
  ready = TRUE;
  set_notice("");
  replace(&account, email, en);
  replace(&connection, status, sn);
  connected = is_connected;
  if (memory_reserved != reserved)
    memory_changed = TRUE;
  memory_reserved = reserved;
  if (rendered_selected != selected) {
    clear(thread_list);
    g_ptr_array_set_size(side_rows, 0);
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
static Row *new_row(Widget *parent, GCallback cb, guint i, gboolean thread) {
  Row *row = g_new0(Row, 1);
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  row->button = gtk_button_new();
  style(row->button, "row");
  if (thread) {
    style(row->button, "thread");
  } else {
    Widget *face = gtk_image_new();
    set_face(face, i);
    add(line, face, 0);
  }
  row->name = label("", "label");
  gtk_label_set_xalign(GTK_LABEL(row->name), 0);
  gtk_label_set_ellipsize(GTK_LABEL(row->name), PANGO_ELLIPSIZE_END);
  row->spinner = gtk_spinner_new();
  row->unread = label("", "count");
  gtk_widget_set_valign(row->unread, GTK_ALIGN_CENTER);
  add(line, row->name, 1);
  add(line, row->spinner, 0);
  add(line, row->unread, 0);
  gtk_container_add(GTK_CONTAINER(row->button), line);
  g_signal_connect(row->button, "clicked", cb, GUINT_TO_POINTER(i));
  add(parent, row->button, 0);
  gtk_widget_show_all(row->button);
  return row;
}
static void set_busy(Widget *spinner, gboolean busy) {
  g_object_set(spinner, "active", busy, "visible", busy, NULL);
}
static void set_row(Row *row, const char *name, size_t n, gboolean busy,
                    guint64 unread, gboolean active) {
  g_autofree char *title = g_strndup(name, n);
  set(row->name, title, strlen(title));
  set_busy(row->spinner, busy);
  g_autofree char *badge = unread > 99 ? g_strdup("99+") : g_strdup_printf("%" G_GUINT64_FORMAT, unread);
  set(row->unread, badge, strlen(badge));
  gtk_widget_set_visible(row->unread, unread > 0);
  GtkStyleContext *context = gtk_widget_get_style_context(row->button);
  if (active)
    gtk_style_context_add_class(context, "selected");
  else
    gtk_style_context_remove_class(context, "selected");
  GString *hint = g_string_new(title);
  if (busy)
    g_string_append(hint, ", working");
  if (unread)
    g_string_append_printf(hint, ", %" G_GUINT64_FORMAT " unread", unread);
  accessible_name(row->button, hint->str);
  gtk_widget_set_tooltip_text(row->button, n > 20 ? title : NULL);
  g_string_free(hint, TRUE);
}
void window_bot(uint64_t i, const char *name, size_t n, bool busy,
                bool active) {
  static guint threads_after = G_MAXUINT;
  guint slot = bot_count++;
  if (slot == bot_rows->len)
    g_ptr_array_add(bot_rows, new_row(bots, G_CALLBACK(switch_bot), i, FALSE));
  Conversation *chat = conversation(i);
  set_row(g_ptr_array_index(bot_rows, slot), name, n, busy,
          chat->unread + (active ? 0 : chat->unread_in_sides), active);
  if (active && threads_after != slot) {
    threads_after = slot;
    gtk_box_reorder_child(GTK_BOX(bots), threads, slot + 1);
  }
}
void window_side(uint64_t i, const char *name, size_t n, bool busy) {
  guint slot = side_count++;
  if (slot == side_rows->len)
    g_ptr_array_add(side_rows, new_row(thread_list, G_CALLBACK(switch_side), i, TRUE));
  set_row(g_ptr_array_index(side_rows, slot), name, n, busy,
          conversation(i)->unread, side == i);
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
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->activity), FALSE);
    if (!second)
      set_face(p->avatar, i);
    scroll_bounds(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll)), p);
  }
  p->rendered = 0;
  p->enabled = enabled;
  p->busy = busy;
  p->stopping = stopping;
  if (p->share) {
    gtk_widget_set_sensitive(p->share, can_share);
    gtk_widget_set_visible(p->share, can_share);
  }
  set(p->title, name, n);
  g_autofree char *placeholder = g_strdup_printf("Message %.*s", (int)n, name);
  set(p->placeholder, placeholder, strlen(placeholder));
  accessible_name(p->entry, placeholder);
  update_composer(p);
  const char *action = stopping ? "Stopping" : busy ? "Stop work" : "Send message";
  accessible_name(p->send, action);
  gtk_widget_set_tooltip_text(p->send, action);
  gtk_image_set_from_icon_name(
      GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(p->send))),
      busy ? "media-playback-stop-symbolic" : "bloody-send-symbolic", GTK_ICON_SIZE_BUTTON);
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
    gtk_label_set_max_width_chars(GTK_LABEL(l), 64);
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
  gtk_widget_set_halign(l, mine ? GTK_ALIGN_END : GTK_ALIGN_START);
  gtk_widget_set_margin_start(l, mine ? 48 : 0);
  gtk_widget_set_margin_end(l, mine ? 0 : 48);
  gtk_widget_set_margin_top(l, slot && p->mine != mine ? 12 : 0);
  p->mine = mine;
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
  gtk_widget_set_visible(p->detail, n > 0 && gtk_toggle_button_get_active(
                                                 GTK_TOGGLE_BUTTON(p->activity)));
  /* The approval block and a finished reply already say what happened. */
  g_autofree char *text = NULL;
  if (tn || (!sn && same("completed", work_state, wn))) {
    text = g_strdup("");
  } else if (wn && (!sn || same("failed", work_state, wn) ||
                    same("interrupted", work_state, wn))) {
    text = g_strdup_printf("%.*s%s%.*s", (int)wn, work_state, sn ? ". " : "", (int)sn, status);
    text[0] = g_ascii_toupper(text[0]);
  } else {
    text = g_strndup(status, sn);
  }
  set(p->status, text, strlen(text));
  gtk_widget_set_visible(p->status, *text != '\0');
  set_busy(p->spinner, p->busy && !tn);
  gtk_widget_set_visible(p->status_row, *text || n || (p->busy && !tn));
  if (!same(p->token, token, tn))
    p->answered = FALSE;
  gtk_widget_set_sensitive(p->approval, can_answer && !p->answered);
  replace(&p->token, token, tn);
  set(p->action, action, an);
  gtk_widget_set_visible(p->approval, tn > 0);
  fit_details(p);
  p->retry = retry;
  gtk_widget_set_sensitive(p->recover, can_recover);
  gtk_widget_set_visible(p->recover, fresh);
  gtk_widget_set_sensitive(p->choose, TRUE);
  gboolean blocked = !p->enabled && !p->busy && !fresh && !pending_settings;
  gboolean no_model = !g_ptr_array_find_with_equal_func(models, model, g_str_equal, NULL);
  gtk_button_set_label(GTK_BUTTON(p->choose), connected ? "Choose model" : "Reconnect");
  gtk_widget_set_visible(p->choose, blocked && (connected ? no_model
                                                : !g_str_has_suffix(connection, "…")));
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
  update_layout();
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
static void load_style(void) {
  static GtkCssProvider *css;
  GdkRGBA text;
  g_autoptr(GBytes) sheet =
      g_resources_lookup_data("/bloody/style.css", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  if (css) {
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(),
                                                 GTK_STYLE_PROVIDER(css));
    g_object_unref(css);
  }
  css = gtk_css_provider_new();
  gboolean found = gtk_style_context_lookup_color(gtk_widget_get_style_context(window),
                                                  "theme_text_color", &text);
  gboolean dark = found && text.red + text.green + text.blue > 1.5;
  g_autofree char *rules = g_strconcat(
      dark ? "@define-color ground #19191a; @define-color surface #2a2a2b;"
             "@define-color ink #f3f3f4; @define-color muted #a9a9ab;"
             "@define-color accent #cf1b36; @define-color on_accent @ink;"
           : "@define-color ground #fdfdfe; @define-color surface #ededf0;"
             "@define-color ink #161617; @define-color muted #5c5c5f;"
             "@define-color accent #cf1b36; @define-color on_accent @ground;",
      g_bytes_get_data(sheet, NULL), NULL);
  gtk_css_provider_load_from_data(css, rules, -1, NULL);
  gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                            GTK_STYLE_PROVIDER(css),
                                            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}
int main(int argc, char **argv) {
  signal(SIGPIPE, SIG_IGN);
  gtk_init(&argc, &argv);
  fd = connect_service();
  conversations = g_hash_table_new(g_direct_hash, g_direct_equal);
  models = g_ptr_array_new_with_free_func(g_free);
  bot_rows = g_ptr_array_new_with_free_func(g_free);
  side_rows = g_ptr_array_new_with_free_func(g_free);
  memories = g_ptr_array_new_with_free_func(free_memory);
  connection = g_strdup("Connecting…");
  account = g_strdup("");
  model = g_strdup("");
  incoming = g_string_new(NULL);
  window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_icon_theme_add_resource_path(gtk_icon_theme_get_default(), "/bloody/icons");
  load_style();
  GtkSettings *desktop = gtk_settings_get_default();
  g_signal_connect(desktop, "notify::gtk-theme-name", G_CALLBACK(load_style), NULL);
  g_signal_connect(desktop, "notify::gtk-application-prefer-dark-theme",
                   G_CALLBACK(load_style), NULL);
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
  sidebar = box(GTK_ORIENTATION_VERTICAL, 8);
  style(sidebar, "sidebar");
  gtk_widget_set_size_request(sidebar, 240, -1);
  gtk_box_pack_start(GTK_BOX(root), sidebar, FALSE, TRUE, 0);
  bots = box(GTK_ORIENTATION_VERTICAL, 4);
  Widget *sc = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(sc), bots);
  add(sidebar, sc, 1);
  threads = box(GTK_ORIENTATION_VERTICAL, 4);
  thread_list = box(GTK_ORIENTATION_VERTICAL, 4);
  add(threads, thread_list, 0);
  Widget *new_thread = button("New thread", G_CALLBACK(create), "side");
  Widget *new_bot = gtk_button_new(), *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *plus = gtk_image_new_from_icon_name("list-add-symbolic", GTK_ICON_SIZE_BUTTON);
  gtk_widget_set_size_request(plus, 32, 32);
  add(line, plus, 0);
  add(line, label("New bot", "label"), 0);
  gtk_container_add(GTK_CONTAINER(new_bot), line);
  g_signal_connect(new_bot, "clicked", G_CALLBACK(create), "new");
  gtk_label_set_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(new_thread))), 0);
  style(new_thread, "row");
  style(new_thread, "thread");
  style(new_thread, "quiet");
  style(new_bot, "row");
  add(threads, new_thread, 0);
  add(bots, threads, 0);
  add(sidebar, new_bot, 0);
  views = box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous(GTK_BOX(views), TRUE);
  add(root, views, 1);
  for (int i = 0; i < 2; i++) {
    panel(&panels[i], i);
    add(views, panels[i].box, 1);
  }
  gtk_widget_show_all(window);
  set_notice(fd >= 0 ? "Connecting to the local service…" :
                       "Could not reach the local service. Reopen Bloody to reconnect.");
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++) {
    Panel *p = &panels[i];
    Widget *hidden[] = {p->status_row, p->detail, p->approval, p->recover, p->choose};
    for (guint j = 0; j < G_N_ELEMENTS(hidden); j++)
      gtk_widget_hide(hidden[j]);
    update_composer(p);
  }
  update_layout();
  gtk_widget_grab_focus(panels[0].entry);
  if (fd >= 0)
    g_timeout_add(60, poll_state, NULL);
  gtk_main();
  return 0;
}
