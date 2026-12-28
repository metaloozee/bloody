#include "desktop.h"
#include <gtk/gtk.h>
#include <json-c/json.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef GtkWidget Widget;
typedef struct {
  Widget *box, *title, *role, *list, *scroll, *entry, *send, *status, *approval,
      *action, *activity, *composer, *avatar;
  guint index;
  gboolean busy;
  char *token;
} Panel;
static Panel panels[2], *current;
static Widget *window, *sidebar, *grid, *chief, *threads, *identity,
    *settings_button;
static guint selected, side, count;
static GPtrArray *models;
static char *model, *account, *connection, *state;
static guint mode;
static gboolean locked, manual_hide;
static int fd;
static GString *incoming;
static GHashTable *drafts;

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
static void replace(char **dst, const char *s, size_t len) {
  g_free(*dst);
  *dst = g_strndup(s ? s : "", len);
}
static void set(Widget *w, const char *s, size_t len) {
  g_autofree char *copy = g_strndup(s ? s : "", len);
  gtk_label_set_text(GTK_LABEL(w), copy);
}
static void redraw(void) {
  if (state &&
      (!bloody_desktop((uint8_t *)state, strlen(state), selected, side) ||
       blood_last_trap_code()))
    gtk_window_set_title(GTK_WINDOW(window),
                         "Bloody — Unable to load workspace");
}
static void submit(const char *op, guint i, const char *text, const char *key,
                   const char *value) {
  struct json_object *o = json_object_new_object();
  json_object_object_add(o, "op", json_object_new_string(op));
  json_object_object_add(o, "index", json_object_new_int(i));
  json_object_object_add(o, "text", json_object_new_string(text ? text : ""));
  if (key)
    json_object_object_add(o, key, json_object_new_string(value));
  if (!strcmp(op, "settings"))
    json_object_object_add(o, "model", json_object_new_string(text));
  const char *line = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
  if (write(fd, line, strlen(line)) != (ssize_t)strlen(line) ||
      write(fd, "\n", 1) != 1)
    gtk_window_set_title(GTK_WINDOW(window), "Bloody — Connection lost");
  json_object_put(o);
}
static void switch_bot(Widget *w, void *id) {
  selected = GPOINTER_TO_UINT(id);
  side = 0;
  redraw();
}
static void switch_side(Widget *w, void *id) {
  side = GPOINTER_TO_UINT(id);
  redraw();
}
static void toggle(Widget *w, void *data) {
  manual_hide = gtk_widget_get_visible(sidebar);
  gtk_widget_set_visible(sidebar, !manual_hide);
}
static void approve(Widget *w, void *answer) {
  submit("answer", current->index, answer, "token", current->token);
}
static void on_decision(Widget *w, Panel *p) {
  current = p;
  approve(w, !strcmp(gtk_button_get_label(GTK_BUTTON(w)), "Allow once")
                 ? "accept"
                 : "decline");
}
static void send_message(Widget *w, Panel *p) {
  if (p->busy) {
    submit("stop", p->index, "", NULL, NULL);
    return;
  }
  const char *s = gtk_entry_get_text(GTK_ENTRY(p->entry));
  if (!*s || !gtk_widget_get_sensitive(p->entry))
    return;
  submit("send", p->index, s, NULL, NULL);
  gtk_entry_set_text(GTK_ENTRY(p->entry), "");
  gtk_widget_set_sensitive(p->entry, FALSE);
  gtk_widget_set_sensitive(p->send, FALSE);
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
static void create(Widget *w, void *kind) {
  gboolean bot = !strcmp(kind, "new");
  Widget *d = dialog(bot ? "New bot" : "New side thread", "Create");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  Widget *name = gtk_entry_new(), *role = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(name),
                                 bot ? "Name" : "Thread title");
  gtk_entry_set_max_length(GTK_ENTRY(name), 48);
  gtk_entry_set_placeholder_text(GTK_ENTRY(role), "Role and instructions");
  add(v, name, 0);
  if (bot)
    add(v, role, 0);
  else
    gtk_widget_destroy(role);
  gtk_widget_show_all(d);
  if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK)
    submit(kind, selected, gtk_entry_get_text(GTK_ENTRY(name)), "role",
           bot ? gtk_entry_get_text(GTK_ENTRY(role)) : "");
  gtk_widget_destroy(d);
}
static void settings(Widget *w, void *data) {
  Widget *d = dialog("Bot settings", "Save");
  Widget *v = gtk_dialog_get_content_area(GTK_DIALOG(d));
  add(v, label(connection, "title"), 0);
  add(v, label(account, "muted"), 0);
  if (!models->len)
    gtk_dialog_add_button(GTK_DIALOG(d), "Reconnect", GTK_RESPONSE_APPLY);
  Widget *choice = gtk_combo_box_text_new(), *access = gtk_combo_box_text_new();
  for (guint i = 0; i < models->len; i++) {
    char *s = g_ptr_array_index(models, i);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), s);
    if (!strcmp(model, s))
      gtk_combo_box_set_active(GTK_COMBO_BOX(choice), i);
  }
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(access), "AskMe", "Ask me");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(access), "ApproveForMe",
                            "Approve for me");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(access), "FullAccess",
                            "Full access");
  gtk_combo_box_set_active(GTK_COMBO_BOX(access), mode);
  add(v, label("Model", "muted"), 0);
  add(v, choice, 0);
  add(v, label("Permissions", "muted"), 0);
  add(v, access, 0);
  if (locked)
    add(v, label("Stop active work before changing settings.", "muted"), 0);
  gtk_dialog_set_response_sensitive(GTK_DIALOG(d), GTK_RESPONSE_OK,
                                    models->len && !locked);
  gtk_widget_show_all(d);
  int response = gtk_dialog_run(GTK_DIALOG(d));
  if (response == GTK_RESPONSE_APPLY)
    submit("reconnect", 0, "", NULL, NULL);
  if (response == GTK_RESPONSE_OK) {
    g_autofree char *chosen =
        gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(choice));
    const char *value = gtk_combo_box_get_active_id(GTK_COMBO_BOX(access));
    gboolean ok = chosen != NULL;
    if (ok && !strcmp(value, "FullAccess")) {
      Widget *confirm = gtk_message_dialog_new(
          GTK_WINDOW(d), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
          GTK_BUTTONS_OK_CANCEL,
          "Allow commands outside the workspace without sandbox protection for "
          "this bot and its side threads?");
      ok = gtk_dialog_run(GTK_DIALOG(confirm)) == GTK_RESPONSE_OK;
      gtk_widget_destroy(confirm);
    }
    if (ok)
      submit("settings", selected, chosen, "mode", value);
  }
  gtk_widget_destroy(d);
}
static void bottom(GtkAdjustment *a, void *unused) {
  gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) -
                                  gtk_adjustment_get_page_size(a));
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
  p->box = box(GTK_ORIENTATION_VERTICAL, 8);
  style(p->box, "pane");
  Widget *bar = box(GTK_ORIENTATION_HORIZONTAL, 8);
  add(bar,
      button(second ? "Close" : "☰",
             second ? G_CALLBACK(switch_side) : G_CALLBACK(toggle), NULL),
      0);
  p->title = label("Bloody", "title");
  gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_END);
  Widget *profile = box(GTK_ORIENTATION_VERTICAL, 4);
  p->avatar = label("B", "avatar");
  gtk_widget_set_halign(p->avatar, GTK_ALIGN_CENTER);
  add(profile, p->avatar, 0);
  add(profile, p->title, 0);
  add(bar, profile, 1);
  if (!second)
    add(bar, button("＋ Thread", G_CALLBACK(create), "side"), 0);
  else
    add(bar, button("Share result", G_CALLBACK(report), NULL), 0);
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
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc),
                                                     TRUE);
    add(p->box, sc, 0);
  }
  p->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  p->list = box(GTK_ORIENTATION_VERTICAL, 6);
  style(p->list, "messages");
  gtk_container_add(GTK_CONTAINER(p->scroll), p->list);
  add(p->box, p->scroll, 1);
  g_signal_connect(
      gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll)),
      "changed", G_CALLBACK(bottom), NULL);
  p->activity = label("", "muted");
  gtk_label_set_ellipsize(GTK_LABEL(p->activity), PANGO_ELLIPSIZE_MIDDLE);
  add(p->box, p->activity, 0);
  p->status = label("", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(p->status), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(p->status), 40);
  gtk_label_set_selectable(GTK_LABEL(p->status), TRUE);
  add(p->box, p->status, 0);
  p->approval = box(GTK_ORIENTATION_VERTICAL, 5);
  p->action = label("", "title");
  gtk_label_set_line_wrap(GTK_LABEL(p->action), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(p->action), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(p->action), 32);
  add(p->approval, p->action, 0);
  Widget *buttons = box(GTK_ORIENTATION_HORIZONTAL, 6);
  add(buttons, button("Decline", G_CALLBACK(on_decision), p), 1);
  add(buttons, button("Allow once", G_CALLBACK(on_decision), p), 1);
  add(p->approval, buttons, 0);
  add(p->box, p->approval, 0);
  Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 6);
  style(row, "composer");
  p->entry = gtk_entry_new();
  gtk_entry_set_max_length(GTK_ENTRY(p->entry), 12000);
  g_signal_connect(p->entry, "activate", G_CALLBACK(send_message), p);
  p->send = button("↑", G_CALLBACK(send_message), p);
  style(p->send, "send");
  add(row, p->entry, 1);
  add(row, p->send, 0);
  add(p->box, row, 0);
  p->composer = row;
  g_signal_connect(p->box, "size-allocate", G_CALLBACK(limit_width), p);
}
void window_begin(const char *user, size_t n, const char *status, size_t sn,
                  const char *email, size_t en) {
  replace(&account, email, en);
  replace(&connection, status, sn);
  if (n)
    set(identity, user, n);
  clear(grid);
  clear(threads);
  clear(chief);
  count = 0;
  g_ptr_array_set_size(models, 0);
}
void window_bot(uint64_t i, const char *name, size_t n, bool busy,
                bool active) {
  g_autofree char *s = g_strndup(name, n);
  Widget *b = gtk_button_new();
  Widget *v = box(GTK_ORIENTATION_VERTICAL, 5);
  g_autofree char *initial = g_utf8_substring(s, 0, 1);
  Widget *a = label(initial, "avatar");
  style(a, i == 0       ? "big"
           : i % 3 == 1 ? "violet"
           : i % 3 == 2 ? "mint"
                        : "amber");
  if (active)
    style(b, "selected");
  gtk_widget_set_halign(a, GTK_ALIGN_CENTER);
  add(v, a, 0);
  g_autofree char *title = g_strdup_printf("%s%s", busy ? "• " : "", s);
  Widget *l = label(title, "name");
  gtk_label_set_max_width_chars(GTK_LABEL(l), 8);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  add(v, l, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_signal_connect(b, "clicked", G_CALLBACK(switch_bot), GUINT_TO_POINTER(i));
  if (i == 0)
    add(chief, b, 0);
  else {
    gtk_grid_attach(GTK_GRID(grid), b, count % 2, count / 2, 1, 1);
    count++;
  }
}
void window_side(uint64_t i, const char *name, size_t n, bool busy) {
  g_autofree char *s =
      g_strdup_printf("%s%.*s", busy ? "• " : "↳ ", (int)n, name);
  Widget *b = button(s, G_CALLBACK(switch_side), GUINT_TO_POINTER(i));
  if (side == i)
    style(b, "selected");
  add(threads, b, 0);
}
void window_model(const char *name, size_t n) {
  g_ptr_array_add(models, g_strndup(name, n));
}
void window_settings(const char *name, size_t n, uint64_t value, bool busy) {
  replace(&model, name, n);
  mode = value;
  locked = busy;
  gtk_button_set_label(GTK_BUTTON(settings_button),
                       n ? "Settings" : "Choose model");
}
void window_panel(bool second, uint64_t i, const char *name, size_t n,
                  const char *role, size_t r, bool enabled, bool busy,
                  bool can_stop) {
  Panel *p = current = &panels[second];
  if (p->index != i) {
    if (!second || p->index > 0)
      g_hash_table_replace(drafts, GUINT_TO_POINTER(p->index + 1),
                           g_strdup(gtk_entry_get_text(GTK_ENTRY(p->entry))));
    const char *saved = g_hash_table_lookup(drafts, GUINT_TO_POINTER(i + 1));
    gtk_entry_set_text(GTK_ENTRY(p->entry), saved ? saved : "");
  }
  p->index = i;
  p->busy = busy;
  set(p->title, name, n);
  g_autofree char *initial =
      g_utf8_substring(gtk_label_get_text(GTK_LABEL(p->title)), 0, 1);
  gtk_label_set_text(GTK_LABEL(p->avatar), initial);
  set(p->role, role, r);
  g_autofree char *placeholder = g_strdup_printf("Message %.*s…", (int)n, name);
  gtk_entry_set_placeholder_text(GTK_ENTRY(p->entry), placeholder);
  gtk_widget_set_sensitive(p->entry, enabled);
  gtk_widget_set_sensitive(p->send, busy ? can_stop : enabled);
  gtk_button_set_label(GTK_BUTTON(p->send), busy ? "■" : "↑");
  clear(p->list);
}
void window_message(bool mine, const char *s, size_t n) {
  Widget *l = label("", mine ? "mine" : "theirs");
  set(l, s, n);
  gtk_label_set_selectable(GTK_LABEL(l), TRUE);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(l), side ? 32 : 60);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_widget_set_halign(l, mine ? GTK_ALIGN_END : GTK_ALIGN_START);
  add(current->list, l, 0);
}
void window_activity(const char *activity, size_t n, const char *status,
                     size_t sn, const char *token, size_t tn,
                     const char *action, size_t an) {
  Panel *p = current;
  set(p->activity, activity, n);
  gtk_widget_set_visible(p->activity, n > 0);
  set(p->status, status, sn);
  gtk_widget_set_visible(p->status, sn > 0);
  replace(&p->token, token, tn);
  set(p->action, action, an);
  gtk_widget_set_visible(p->approval, tn > 0);
  gtk_widget_show_all(p->list);
}
void window_end(bool has_side) {
  gtk_widget_show_all(chief);
  gtk_widget_show_all(grid);
  gtk_widget_show_all(threads);
  gtk_widget_set_visible(panels[1].box, has_side);
  gtk_widget_set_visible(
      sidebar, !manual_hide && (!has_side ||
                                gtk_widget_get_allocated_width(window) > 1180));
}
static gboolean poll_state(gpointer unused) {
  char buf[65536];
  ssize_t n;
  while ((n = recv(fd, buf, sizeof buf, MSG_DONTWAIT)) > 0)
    g_string_append_len(incoming, buf, n);
  if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
    gtk_window_set_title(GTK_WINDOW(window),
                         "Bloody — Disconnected. Reopen to reconnect.");
    gtk_widget_set_sensitive(gtk_bin_get_child(GTK_BIN(window)), FALSE);
    return G_SOURCE_REMOVE;
  }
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
  if (fd < 0) {
    g_printerr("Cannot reach bloodyd\n");
    return 1;
  }
  drafts = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  models = g_ptr_array_new_with_free_func(g_free);
  connection = g_strdup("Connecting…");
  account = g_strdup("");
  model = g_strdup("");
  incoming = g_string_new(NULL);
  GtkCssProvider *css = gtk_css_provider_new();
  gtk_css_provider_load_from_data(
      css,
      "window {font-family: Cantarell, sans-serif; font-size: 15px; "
      "background: @theme_base_color;}"
      ".sidebar {background: alpha(@theme_fg_color,0.045);padding:20px "
      "12px;border-right:1px solid alpha(@theme_fg_color,0.11);}"
      "button "
      "{background:none;border:none;box-shadow:none;border-radius:12px;padding:"
      "7px;color:@theme_fg_color;}"
      "button:hover,button.selected "
      "{background:alpha(#2584fa,0.12);color:#2682f7;}"
      ".title {font-weight:bold;font-size:16px;} .name {font-size:13px;}"
      ".muted {color:alpha(@theme_fg_color,0.68);font-size:13px;}"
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
      ".composer entry "
      "{background:none;box-shadow:none;border:none;padding:6px 12px;}"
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
  Widget *root = box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_container_add(GTK_CONTAINER(window), root);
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
  gtk_widget_hide(panels[1].box);
  gtk_widget_hide(panels[0].approval);
  g_timeout_add(60, poll_state, NULL);
  gtk_main();
  return 0;
}
