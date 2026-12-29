#define _GNU_SOURCE
#include "desktop.h"
#include "imp.h"
#include <errno.h>
#include <dlfcn.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <json-c/json.h>
#include <math.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef GtkWidget Widget;
typedef struct {
  GtkTextBuffer *draft;
  char *pending, *saved;
  guint index, pending_timeout, save_timeout;
  guint64 messages, replies, unread, unread_in_sides;
  double scroll;
  gboolean follows, seen;
} Conversation;
typedef struct {
  Widget *box, *body, *title, *list, *scroll, *entry, *entry_scroll, *placeholder,
      *send, *status_row, *status, *activity, *approval, *action, *dock, *recover,
      *choose, *share, *leave, *latest;
  GPtrArray *bubbles;
  Conversation *chat;
  guint index, rendered, align_id, back, author, bot;
  enum { CLEAR, CHOOSE_MODEL, RECONNECT_PROVIDER } way;
  int width, left, column, list_height, dock_height;
  gboolean entry_overflows, gliding, mine, spoke, busy, enabled, stopping, retry, adjusting, answered, worked;
  gint64 asked_at;
  char *token, *provider;
} Panel;
typedef struct {
  Widget *button, *name, *busy, *unread;
  Widget *face;
  guint look;
} Row;
typedef struct {
  Widget *layer, *holder, *card, *body, *actions, *cancel, *ok;
  GMainLoop *loop;
  int response;
} Sheet;
typedef struct {
  char *name;
  guint left, minutes;
  gint64 resets_at;
} Limit;
typedef struct {
  uint64_t id;
  char *text;
  gboolean always;
} Memory;

typedef struct {
  guint64 id;
  char *title, *task, *cadence, *next;
  gboolean paused, stopped, running;
  GPtrArray *runs;
} Schedule;

static Panel panels[2], *current;
static Widget *window, *stage, *sidebar, *roster, *show_sidebar, *views, *bots,
    *service_notice;
static guint selected, side, rendered_selected, bot_count,
    memory_count, memory_reserved;
static GPtrArray *models, *bot_rows, *bot_ids, *memories;
static GHashTable *conversations;
static GList *sheets;
/* The programs that run bots, each with the account signed in to it. */
typedef struct {
  const char *name, *logo;
  char *account, *connection, *usage, *reason, *credits;
  GPtrArray *limits;
  gboolean connected, installed;
} Provider;
static Provider providers[] = {{.name = "Codex", .logo = "bloody-codex-symbolic"},
                               {.name = "Claude", .logo = "bloody-claude-symbolic"}};
typedef struct {
  guint provider;
  char *id, *name;
} Model;
static Widget *usage_list;
static gboolean usage_asked;
static Widget *memory_list, *memory_add;
static GPtrArray *schedules;
static void (*schedules_changed)(void);
static char *model, *state;
static guint provider, mode;
static gboolean ready, owner_active, stops_work, has_session,
    pending_settings, memory_changed, has_side, reconnect_available;
static enum { SIDEBAR_AUTO, SIDEBAR_OPEN, SIDEBAR_CLOSED } sidebar_choice;
static const char *permission_names[] = {"Ask me", "Approve for me", "Full access"};
static int fd;
static const int NARROW = 640, COLUMN = 720, MEMORY_BYTES = 2000;
static GString *incoming;

typedef struct {
  double x, y, alpha;
} Pose;
typedef struct {
  Widget *widget;
  Pose from, at, to;
  gint64 started;
  guint tick;
  int length;
  void (*done)(Widget *);
} Motion;
static const Pose AT_REST = {0, 0, 1};
enum { ENTER_MS = 200, EXIT_MS = 150, WHEEL_MS = 150, SHEET_RISE = 8, PANE_TRAVEL = 24, LONGEST_RISE = 160, LONGEST_SLIDE = 120, LONGEST_HOLD_MS = 100 };
static gboolean pointer_led;
static gboolean desktop_animates(void) {
  gboolean on;
  g_object_get(gtk_settings_get_default(), "gtk-enable-animations", &on, NULL);
  return on;
}
static gboolean lively(void) {
  return pointer_led && desktop_animates();
}
static double bezier(double s, double first, double second) {
  return 3 * (1 - s) * (1 - s) * s * first + 3 * (1 - s) * s * s * second + s * s * s;
}
static double ease_out(double progress) {
  double low = 0, high = 1, s = progress;
  for (int i = 0; i < 16; i++) {
    if (bezier(s, 0.23, 0.32) < progress)
      low = s;
    else
      high = s;
    s = (low + high) / 2;
  }
  return bezier(s, 1, 1);
}
static double progress_at(gint64 *started, GdkFrameClock *clock, int length) {
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  if (!*started)
    *started = now;
  return CLAMP((now - *started) / (length * 1000.0), 0, 1);
}
static gboolean draw_posed(Widget *w, cairo_t *cr, Motion *m) {
  int scale = gtk_widget_get_scale_factor(w);
  if (m->at.alpha == 1 && !m->at.x && !m->at.y)
    return FALSE;
  cairo_push_group(cr);
  cairo_translate(cr, round(m->at.x * scale) / scale, round(m->at.y * scale) / scale);
  GTK_WIDGET_GET_CLASS(w)->draw(w, cr);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, m->at.alpha);
  return TRUE;
}
static Motion *motion(Widget *w) {
  Motion *m = g_object_get_data(G_OBJECT(w), "motion");
  if (!m) {
    m = g_new0(Motion, 1);
    m->widget = w;
    m->at = m->to = AT_REST;
    g_object_set_data_full(G_OBJECT(w), "motion", m, g_free);
    g_signal_connect(w, "draw", G_CALLBACK(draw_posed), m);
  }
  return m;
}
static void arrive(Motion *m) {
  m->at = m->to;
  m->tick = 0;
  gtk_widget_queue_draw(m->widget);
  if (m->done)
    m->done(m->widget);
}
static gboolean advance(Widget *w, GdkFrameClock *clock, gpointer data) {
  Motion *m = data;
  double t = progress_at(&m->started, clock, m->length);
  if (t >= 1) {
    arrive(m);
    return G_SOURCE_REMOVE;
  }
  double e = ease_out(t);
  m->at.x = m->from.x + (m->to.x - m->from.x) * e;
  m->at.y = m->from.y + (m->to.y - m->from.y) * e;
  m->at.alpha = m->from.alpha + (m->to.alpha - m->from.alpha) * e;
  gtk_widget_queue_draw(w);
  return G_SOURCE_CONTINUE;
}
static void move_to(Widget *w, Pose to, int length) {
  Motion *m = motion(w);
  m->from = m->at;
  m->to = to;
  m->started = 0;
  m->length = length;
  if (length && gtk_widget_get_mapped(window)) {
    if (!m->tick)
      m->tick = gtk_widget_add_tick_callback(w, advance, m, NULL);
    gtk_widget_queue_draw(w);
    return;
  }
  if (m->tick)
    gtk_widget_remove_tick_callback(w, m->tick);
  arrive(m);
}
static void enter_from(Widget *w, Pose start, int length) {
  if (length)
    motion(w)->at = start;
  move_to(w, AT_REST, length);
}
static gboolean destroy_later(gpointer w) {
  gtk_widget_destroy(w);
  return G_SOURCE_REMOVE;
}
static void ghost_gone(Widget *w) {
  gtk_widget_hide(w);
  g_idle_add(destroy_later, w);
}
static Widget *last_ghost;
static void finish_layout(void) {
  gtk_container_check_resize(GTK_CONTAINER(window));
}
static void leave_ghost(Widget *w, double alpha, double x, double y, int length, gboolean filled) {
  if (length)
    finish_layout();
  int left, top, width = gtk_widget_get_allocated_width(w), height = gtk_widget_get_allocated_height(w);
  if (!length || !gtk_widget_get_mapped(w) || !gtk_widget_translate_coordinates(w, stage, 0, 0, &left, &top))
    return;
  int before = MIN(left, PANE_TRAVEL), above = MIN(top, PANE_TRAVEL);
  int after = CLAMP(gtk_widget_get_allocated_width(stage) - left - width, 0, PANE_TRAVEL);
  int below = CLAMP(gtk_widget_get_allocated_height(stage) - top - height, 0, PANE_TRAVEL);
  int scale = gtk_widget_get_scale_factor(w);
  cairo_surface_t *surface = gdk_window_create_similar_image_surface(
      gtk_widget_get_window(window), CAIRO_FORMAT_ARGB32, (before + width + after) * scale,
      (above + height + below) * scale, scale);
  cairo_t *cr = cairo_create(surface);
  cairo_translate(cr, before, above);
  if (filled)
    gtk_render_background(gtk_widget_get_style_context(window), cr, 0, 0, width, height);
  gtk_widget_draw(w, cr);
  cairo_destroy(cr);
  Widget *ghost = gtk_image_new_from_surface(surface);
  cairo_surface_destroy(surface);
  gtk_widget_set_halign(ghost, GTK_ALIGN_START);
  gtk_widget_set_valign(ghost, GTK_ALIGN_START);
  gtk_widget_set_margin_start(ghost, left - before);
  gtk_widget_set_margin_top(ghost, top - above);
  gtk_overlay_add_overlay(GTK_OVERLAY(stage), ghost);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(stage), ghost, TRUE);
  gtk_widget_show(ghost);
  motion(ghost)->at.alpha = alpha;
  motion(ghost)->done = ghost_gone;
  move_to(ghost, (Pose){x, y, 0}, length);
  g_set_weak_pointer(&last_ghost, ghost);
}
typedef struct {
  GtkBin parent;
} Column;
typedef struct {
  GtkBinClass parent;
} ColumnClass;
G_DEFINE_TYPE(Column, column, GTK_TYPE_BIN)
enum { COLUMN_MARGIN = 16 };
static int column_width(int room) {
  return MAX(1, MIN(COLUMN, room - 2 * COLUMN_MARGIN));
}
static GtkSizeRequestMode column_mode(Widget *w) {
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}
static void column_request_width(Widget *w, int *least, int *natural) {
  gtk_widget_get_preferred_width(gtk_bin_get_child(GTK_BIN(w)), least, natural);
  *least += 2 * COLUMN_MARGIN;
  *natural += 2 * COLUMN_MARGIN;
}
static void column_request_height(Widget *w, int width, int *least, int *natural) {
  gtk_widget_get_preferred_height_for_width(gtk_bin_get_child(GTK_BIN(w)), column_width(width), least, natural);
}
static void column_allocate(Widget *w, GtkAllocation *room) {
  int width = column_width(room->width);
  GtkAllocation inside = {room->x + MAX(COLUMN_MARGIN, (room->width - width) / 2), room->y, width, room->height};
  gtk_widget_set_allocation(w, room);
  gtk_widget_size_allocate(gtk_bin_get_child(GTK_BIN(w)), &inside);
}
static void column_class_init(ColumnClass *type) {
  GtkWidgetClass *w = GTK_WIDGET_CLASS(type);
  w->get_request_mode = column_mode;
  w->get_preferred_width = column_request_width;
  w->get_preferred_height_for_width = column_request_height;
  w->size_allocate = column_allocate;
}
static void column_init(Column *column) {
  gtk_widget_set_has_window(GTK_WIDGET(column), FALSE);
}
static Widget *centred(Widget *child) {
  Widget *w = g_object_new(column_get_type(), NULL);
  gtk_container_add(GTK_CONTAINER(w), child);
  return w;
}
typedef struct {
  GtkAdjustment *across;
  double from, to;
  gint64 started;
  guint tick;
} Glide;
static gboolean glide_on(Widget *w, GdkFrameClock *clock, gpointer data) {
  Glide *g = data;
  double t = progress_at(&g->started, clock, WHEEL_MS);
  gtk_adjustment_set_value(g->across, g->from + (g->to - g->from) * ease_out(t));
  if (t < 1)
    return G_SOURCE_CONTINUE;
  g->tick = 0;
  return G_SOURCE_REMOVE;
}
static void stop_glide(Widget *scroll) {
  Glide *g = g_object_get_data(G_OBJECT(scroll), "glide");
  if (g && g->tick) {
    gtk_widget_remove_tick_callback(scroll, g->tick);
    g->tick = 0;
  }
}
static gboolean whole_notches(GdkEventScroll *event, double *notches) {
  double across;
  if (gdk_event_get_scroll_deltas((GdkEvent *)event, &across, notches))
    return *notches != 0 && across == 0 && *notches == round(*notches);
  *notches = event->direction == GDK_SCROLL_UP ? -1 : 1;
  return event->direction == GDK_SCROLL_UP || event->direction == GDK_SCROLL_DOWN;
}
static void glide_to(Widget *scroll, double to) {
  Glide *g = g_object_get_data(G_OBJECT(scroll), "glide");
  g->from = gtk_adjustment_get_value(g->across);
  g->to = to;
  g->started = 0;
  if (!g->tick)
    g->tick = gtk_widget_add_tick_callback(scroll, glide_on, g, NULL);
}
static gboolean wheel_turned(Widget *scroll, GdkEventScroll *event, Glide *g) {
  double notches, page = gtk_adjustment_get_page_size(g->across), now = gtk_adjustment_get_value(g->across);
  if (!whole_notches(event, &notches) || !desktop_animates()) {
    stop_glide(scroll);
    return FALSE;
  }
  double to = CLAMP((g->tick ? g->to : now) + notches * pow(page, 2.0 / 3.0),
                    gtk_adjustment_get_lower(g->across), gtk_adjustment_get_upper(g->across) - page);
  if (to == now && !g->tick)
    return FALSE;
  glide_to(scroll, to);
  return TRUE;
}
static void glide_wheel(Widget *scroll) {
  Glide *g = g_new0(Glide, 1);
  g->across = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
  g_object_set_data_full(G_OBJECT(scroll), "glide", g, g_free);
  g_signal_connect(scroll, "scroll-event", G_CALLBACK(wheel_turned), g);
}
static void point_at(Widget *w, GdkWindow *surface) {
  g_autoptr(GdkCursor) hand = gtk_widget_is_sensitive(w)
      ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer") : NULL;
  gdk_window_set_cursor(surface, hand);
}
static gboolean set_hand(GSignalInvocationHint *hint, guint n, const GValue *values, gpointer unused) {
  Widget *w = g_value_get_object(values);
  if (!gtk_widget_get_realized(w))
    return TRUE;
  if (GTK_IS_BUTTON(w) && gtk_button_get_event_window(GTK_BUTTON(w)))
    point_at(w, gtk_button_get_event_window(GTK_BUTTON(w)));
  else if (GTK_IS_MENU(w))
    point_at(w, gtk_widget_get_window(w));
  return TRUE;
}
static void show_hand_over_controls(void) {
  static const char *const moments[] = {"realize", "state-flags-changed"};
  g_type_class_unref(g_type_class_ref(GTK_TYPE_WIDGET));
  for (guint i = 0; i < G_N_ELEMENTS(moments); i++)
    g_signal_add_emission_hook(g_signal_lookup(moments[i], GTK_TYPE_WIDGET), 0, set_hand, NULL, NULL);
}
static Widget *box(GtkOrientation direction, int spacing) {
  return gtk_box_new(direction, spacing);
}
static void add(Widget *parent, Widget *child, int expand) {
  gtk_box_pack_start(GTK_BOX(parent), child, expand, expand, 0);
}
static void style(Widget *w, const char *css) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), css);
}
static void set_class(Widget *w, const char *name, gboolean on) {
  GtkStyleContext *context = gtk_widget_get_style_context(w);
  if (on)
    gtk_style_context_add_class(context, name);
  else
    gtk_style_context_remove_class(context, name);
}
static Widget *label(const char *text, const char *css) {
  Widget *w = gtk_label_new(text);
  style(w, css);
  return w;
}
/* Tells keyboard users where they are. The frame is what looks like the control when the control has no edge of its own. */
static gboolean frame_focus(Widget *w, GdkEventFocus *event, Widget *frame) {
  set_class(frame, "focused", event->in);
  return FALSE;
}
static void ring(Widget *control, Widget *frame) {
  g_signal_connect(control, "focus-in-event", G_CALLBACK(frame_focus), frame);
  g_signal_connect(control, "focus-out-event", G_CALLBACK(frame_focus), frame);
}
/* Tab goes from control to control. Words are not one, so it passes them by.
   Arrow keys still reach them to select and copy. */
static gboolean pass_words(Widget *w, GtkDirectionType direction, gpointer unused) {
  gboolean tab = direction == GTK_DIR_TAB_FORWARD || direction == GTK_DIR_TAB_BACKWARD;
  if (tab && w != panels[0].latest && w != panels[1].latest)
    g_signal_stop_emission_by_name(w, "focus");
  return FALSE;
}
static Widget *selectable(Widget *text) {
  gtk_label_set_selectable(GTK_LABEL(text), TRUE);
  g_signal_connect(text, "focus", G_CALLBACK(pass_words), NULL);
  return text;
}
/* A region that has more than it shows is a stop, and the arrow keys scroll it. */
static void scroll_stop(GtkAdjustment *a, Widget *scroll) {
  gtk_widget_set_can_focus(scroll, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) >= 1);
}
static gboolean scroll_key(Widget *w, GdkEventKey *key, gpointer unused) {
  gboolean handled = FALSE;
  if (!gtk_widget_is_focus(w) || (key->keyval != GDK_KEY_Up && key->keyval != GDK_KEY_Down))
    return FALSE;
  g_signal_emit_by_name(w, "scroll-child",
                        key->keyval == GDK_KEY_Up ? GTK_SCROLL_STEP_UP : GTK_SCROLL_STEP_DOWN, FALSE, &handled);
  return TRUE;
}
static Widget *scroller(const char *name) {
  Widget *w = gtk_scrolled_window_new(NULL, NULL);
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w));
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  g_object_set(gtk_widget_get_accessible(w), "accessible-name", name, NULL);
  gtk_widget_set_can_focus(w, FALSE);
  g_signal_connect(a, "changed", G_CALLBACK(scroll_stop), w);
  g_signal_connect(w, "key-press-event", G_CALLBACK(scroll_key), NULL);
  glide_wheel(w);
  return w;
}
static Widget *wrapped(const char *text, const char *css, int width) {
  Widget *w = label(text, css);
  gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(w), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(w), width);
  gtk_label_set_xalign(GTK_LABEL(w), 0);
  return w;
}
static Widget *button(const char *text, GCallback cb, void *data) {
  Widget *w = gtk_button_new_with_label(text);
  g_signal_connect(w, "clicked", cb, data);
  return w;
}
static void drop_tooltip(Widget *w, gpointer unused) {
  gtk_widget_set_has_tooltip(w, FALSE);
}
static gboolean restore_tooltip(Widget *w, GdkEvent *event, gpointer unused) {
  gtk_widget_set_has_tooltip(w, TRUE);
  return GDK_EVENT_PROPAGATE;
}
static Widget *icon_button(const char *icon, const char *name, GCallback cb,
                           void *data) {
  Widget *w = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
  style(w, "icon");
  g_object_set(gtk_widget_get_accessible(w), "accessible-name", name, NULL);
  gtk_widget_set_tooltip_text(w, name);
  g_signal_connect(w, "clicked", G_CALLBACK(drop_tooltip), NULL);
  g_signal_connect(w, "enter-notify-event", G_CALLBACK(restore_tooltip), NULL);
  g_signal_connect(w, "clicked", cb, data);
  return w;
}
static void accessible_name(Widget *w, const char *s) {
  g_object_set(gtk_widget_get_accessible(w), "accessible-name", s, NULL);
}
static guint automatic_look(guint bot) {
  static const guint looks[] = {IMP, BRAMBLE, DROWSE, PETAL, FIZZ, ROOK, BITE, DASH, ORACLE, CROWN, PIP, JINX};
  return looks[bot ? 1 + (bot - 1) % (G_N_ELEMENTS(looks) - 1) : 0];
}
static guint look_of(guint bot) {
  Row *row = bot < bot_ids->len ? g_ptr_array_index(bot_ids, bot) : NULL;
  return row && row->look ? row->look : automatic_look(bot);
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
enum { ENTRY_ROW = 32, TALLEST_ENTRY = 144, ENTRY_SIDE = 8, ENTRY_ABOVE = 6, ENTRY_BELOW = 4, ENOUGH_TO_FILL_IT = 4096 };
static void fit_entry(Panel *p) {
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->entry));
  int width = gtk_widget_get_allocated_width(p->entry_scroll) - 2 * ENTRY_SIDE, height;
  if (width <= 0)
    return;
  GtkTextIter first, last;
  gtk_text_buffer_get_start_iter(buffer, &first);
  gtk_text_buffer_get_iter_at_offset(buffer, &last, ENOUGH_TO_FILL_IT);
  g_autofree char *text = gtk_text_buffer_get_text(buffer, &first, &last, FALSE);
  g_autoptr(PangoLayout) rows = gtk_widget_create_pango_layout(p->entry, text);
  pango_layout_set_width(rows, width * PANGO_SCALE);
  pango_layout_set_wrap(rows, PANGO_WRAP_WORD_CHAR);
  pango_layout_get_pixel_size(rows, NULL, &height);
  height += ENTRY_ABOVE + ENTRY_BELOW;
  p->entry_overflows = height > TALLEST_ENTRY;
  height = CLAMP(height, ENTRY_ROW, TALLEST_ENTRY);
  GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(p->entry_scroll);
  gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, p->entry_overflows ? GTK_POLICY_AUTOMATIC : GTK_POLICY_EXTERNAL);
  if (gtk_scrolled_window_get_min_content_height(scroll) == height)
    return;
  gtk_scrolled_window_set_min_content_height(scroll, -1);
  gtk_scrolled_window_set_max_content_height(scroll, height);
  gtk_scrolled_window_set_min_content_height(scroll, height);
}
static void entry_allocated(Widget *w, GtkAllocation *area, Panel *p) {
  if (!p->entry_overflows)
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w)), 0);
}
static void update_composer(Panel *p) {
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->entry));
  gboolean empty = gtk_text_buffer_get_char_count(buffer) == 0;
  gtk_widget_set_visible(p->placeholder, empty);
  fit_entry(p);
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
static void respond(Sheet *sheet, int response) {
  sheet->response = response;
  g_main_loop_quit(sheet->loop);
}
static void suspend(const char *message) {
  ready = FALSE;
  set_notice(message);
  for (GList *l = sheets; l; l = l->next)
    respond(l->data, GTK_RESPONSE_CANCEL);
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
  return send_request(o);
}
/* Window buttons sit in whichever header is at the window's edge, on the side the desktop puts them. */
static Widget *controls[4][2];
/* The right pane shows either a side thread or one of these views over it. */
static Widget *hide_sidebar;
static struct {
  enum { NOTHING, PREVIEW, ACTIVITY } kind;
  Widget *box, *body, *title, *close, *scroll, *text, *image, *note, *opener;
  guint owner;
  char *path, *shown;
  gint64 changed, size;
} viewer;
static guint show_anyway;
static void show_new_size(void) {
  if (!show_anyway)
    return;
  g_source_remove(show_anyway);
  show_anyway = 0;
  gdk_window_thaw_updates(gtk_widget_get_window(window));
}
static gboolean desktop_kept_the_size(gpointer unused) {
  show_new_size();
  return G_SOURCE_REMOVE;
}
static void hold_old_size(void) {
  if (show_anyway)
    return;
  gdk_window_freeze_updates(gtk_widget_get_window(window));
  show_anyway = g_timeout_add(LONGEST_HOLD_MS, desktop_kept_the_size, NULL);
}
static void window_control(Widget *w, void *name) {
  if (!strcmp(name, "close"))
    gtk_window_close(GTK_WINDOW(window));
  else if (!strcmp(name, "minimize"))
    gtk_window_iconify(GTK_WINDOW(window));
  else {
    hold_old_size();
    if (gtk_window_is_maximized(GTK_WINDOW(window)))
      gtk_window_unmaximize(GTK_WINDOW(window));
    else
      gtk_window_maximize(GTK_WINDOW(window));
  }
}
static gboolean maximized;
static gboolean lists(const char *side, const char *name) {
  g_auto(GStrv) names = g_strsplit(side, ",", -1);
  for (guint i = 0; names[i]; i++)
    if (!strcmp(g_strstrip(names[i]), name))
      return TRUE;
  return FALSE;
}
static char *with_minimize_and_maximize(const char *layout) {
  g_auto(GStrv) sides = g_strsplit(layout, ":", 2);
  const char *left = sides[0] ? sides[0] : "", *right = sides[0] && sides[1] ? sides[1] : "";
  static const char *const wanted[] = {"minimize", "maximize"};
  g_autoptr(GString) missing = g_string_new(NULL);
  for (guint i = 0; i < G_N_ELEMENTS(wanted); i++)
    if (!lists(left, wanted[i]) && !lists(right, wanted[i]))
      g_string_append_printf(missing, "%s,", wanted[i]);
  if (lists(left, "close"))
    return g_strdup_printf("%s,%s:%s", left, missing->str, right);
  return lists(right, "close") ? g_strdup_printf("%s:%s%s", left, missing->str, right) : g_strdup(layout);
}
static void fill_controls(void) {
  static const char *const known[][2] = {
      {"minimize", "Minimize"}, {"maximize", "Maximize"}, {"close", "Close"}};
  g_autofree char *desktop_layout = NULL;
  g_object_get(gtk_settings_get_default(), "gtk-decoration-layout", &desktop_layout, NULL);
  g_autofree char *layout = with_minimize_and_maximize(desktop_layout ? desktop_layout : ":close");
  g_auto(GStrv) sides = g_strsplit(layout, ":", 2);
  gboolean large = maximized;
  for (guint region = 0; region < G_N_ELEMENTS(controls); region++)
    for (guint right = 0; right < 2 && sides[0]; right++) {
      Widget *holder = controls[region][right], *had = gtk_container_get_focus_child(GTK_CONTAINER(holder));
      const char *name = had && gtk_widget_is_focus(had) ? g_object_get_data(G_OBJECT(had), "name") : NULL;
      clear(holder);
      g_auto(GStrv) names = g_strsplit(right && sides[1] ? sides[1] : right ? "" : sides[0], ",", -1);
      for (guint i = 0; names[i]; i++)
        for (guint k = 0; k < G_N_ELEMENTS(known); k++)
          if (!strcmp(g_strstrip(names[i]), known[k][0])) {
            gboolean restore = large && k == 1;
            g_autofree char *icon = g_strdup_printf("bloody-%s-symbolic", restore ? "restore" : known[k][0]);
            Widget *w = icon_button(icon, restore ? "Restore" : known[k][1],
                                    G_CALLBACK(window_control), (void *)known[k][0]);
            g_object_set_data(G_OBJECT(w), "name", (void *)known[k][0]);
            add(holder, w, 0);
            gtk_widget_show_all(w);
            /* Maximizing swaps this button for Restore. */
            if (name == known[k][0])
              gtk_widget_grab_focus(w);
          }
    }
}
static gboolean window_state(Widget *w, GdkEventWindowState *event, gpointer unused) {
  /* GtkWindow itself learns this only after the handlers have run. */
  if (event->changed_mask & GDK_WINDOW_STATE_MAXIMIZED) {
    maximized = (event->new_window_state & GDK_WINDOW_STATE_MAXIMIZED) != 0;
    fill_controls();
  }
  return FALSE;
}
static gboolean header_event(Widget *w, GdkEvent *event, gpointer unused) {
  static double x, y;
  static gboolean held, just_moved, second_grab;
  enum { STEADY_HAND = 3 };
  gboolean on_a_button = event->any.window != gtk_widget_get_window(w);
  if (on_a_button)
    return FALSE;
  if (event->type == GDK_2BUTTON_PRESS && event->button.button == 1) {
    held = second_grab;
    if (!second_grab)
      window_control(NULL, "maximize");
  } else if (event->type == GDK_BUTTON_PRESS && event->button.button == 1) {
    held = TRUE;
    second_grab = just_moved;
    just_moved = FALSE;
    x = event->button.x_root;
    y = event->button.y_root;
  } else if (event->type == GDK_BUTTON_PRESS && event->button.button == 3) {
    gdk_window_show_window_menu(gtk_widget_get_window(window), event);
  } else if (event->type == GDK_BUTTON_RELEASE) {
    held = FALSE;
  } else if (event->type == GDK_MOTION_NOTIFY && held &&
             hypot(event->motion.x_root - x, event->motion.y_root - y) >= STEADY_HAND) {
    held = FALSE;
    just_moved = TRUE;
    gtk_window_begin_move_drag(GTK_WINDOW(window), 1, x, y, event->motion.time);
  } else {
    return FALSE;
  }
  return TRUE;
}
/* A header is also the window's title bar. */
static Widget *header(Widget *parent, guint region) {
  Widget *handle = gtk_event_box_new(), *bar = box(GTK_ORIENTATION_HORIZONTAL, 8);
  style(bar, "header");
  gtk_widget_add_events(handle, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK);
  g_signal_connect(handle, "event", G_CALLBACK(header_event), NULL);
  for (guint right = 0; right < 2; right++) {
    Widget *holder = controls[region][right] = box(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_no_show_all(holder, TRUE);
    if (right)
      gtk_box_pack_end(GTK_BOX(bar), holder, FALSE, FALSE, 0);
    else
      add(bar, holder, 0);
  }
  gtk_container_add(GTK_CONTAINER(handle), bar);
  add(parent, handle, 0);
  return bar;
}
typedef struct {
  GtkContainer parent;
  Widget *parts[4];
} Split;
typedef struct {
  GtkContainerClass parent;
} SplitClass;
G_DEFINE_TYPE(Split, split, GTK_TYPE_CONTAINER)
enum { DIVIDER_WIDTH = 9, LEAST_PANE = 400, WIDEST_PANE = 752, PANE_STEP = 24 };
static Widget *divider;
static int chosen_pane;
static int least_width(Widget *w) {
  int least;
  gtk_widget_get_preferred_width(w, &least, NULL);
  return least;
}
static int pane_width(Widget *left, Widget *right, int room) {
  int both = room - DIVIDER_WIDTH, comfortable = MIN(LEAST_PANE, both / 2);
  int most = MIN(both - MAX(least_width(left), comfortable), WIDEST_PANE), least = MAX(least_width(right), MIN(comfortable, most));
  return CLAMP(chosen_pane ? chosen_pane : both / 2, least, MAX(least, most));
}
static Widget *right_pane(void) {
  return gtk_widget_get_visible(viewer.box) ? viewer.box : panels[1].box;
}
static GType split_child(GtkContainer *c) {
  return GTK_TYPE_WIDGET;
}
static void split_add(GtkContainer *c, Widget *child) {
  Split *split = (Split *)c;
  for (guint i = 0; i < G_N_ELEMENTS(split->parts); i++)
    if (!split->parts[i]) {
      split->parts[i] = child;
      gtk_widget_set_parent(child, GTK_WIDGET(c));
      return;
    }
}
static void split_remove(GtkContainer *c, Widget *child) {
  Split *split = (Split *)c;
  for (guint i = 0; i < G_N_ELEMENTS(split->parts); i++)
    if (split->parts[i] == child) {
      split->parts[i] = NULL;
      gtk_widget_unparent(child);
    }
}
static void split_forall(GtkContainer *c, gboolean internals, GtkCallback call, gpointer data) {
  for (guint i = 0; i < G_N_ELEMENTS(((Split *)c)->parts); i++)
    if (((Split *)c)->parts[i])
      call(((Split *)c)->parts[i], data);
}
static void split_request_width(Widget *w, int *least, int *natural) {
  *least = *natural = 0;
  for (guint i = 0; i < G_N_ELEMENTS(((Split *)w)->parts); i++) {
    Widget *part = ((Split *)w)->parts[i];
    int a, b;
    if (!part || !gtk_widget_get_visible(part))
      continue;
    gtk_widget_get_preferred_width(part, &a, &b);
    *least += a;
    *natural += b;
  }
}
static void split_request_height(Widget *w, int *least, int *natural) {
  *least = *natural = 0;
  for (guint i = 0; i < G_N_ELEMENTS(((Split *)w)->parts); i++) {
    Widget *part = ((Split *)w)->parts[i];
    int a, b;
    if (!part || !gtk_widget_get_visible(part))
      continue;
    gtk_widget_get_preferred_height(part, &a, &b);
    *least = MAX(*least, a);
    *natural = MAX(*natural, b);
  }
}
static void split_allocate(Widget *w, GtkAllocation *room) {
  Widget *left = panels[0].box, *right = right_pane();
  gtk_widget_set_allocation(w, room);
  GtkAllocation first = *room, edge = *room, second = *room;
  if (gtk_widget_get_visible(left) && gtk_widget_get_visible(right)) {
    second.width = pane_width(left, right, room->width);
    edge.width = DIVIDER_WIDTH;
    first.width = room->width - edge.width - second.width;
    edge.x += first.width;
    second.x = edge.x + edge.width;
  }
  if (gtk_widget_get_visible(left))
    gtk_widget_size_allocate(left, &first);
  if (gtk_widget_get_visible(divider))
    gtk_widget_size_allocate(divider, &edge);
  if (gtk_widget_get_visible(right))
    gtk_widget_size_allocate(right, &second);
}
static void split_class_init(SplitClass *type) {
  GtkContainerClass *c = GTK_CONTAINER_CLASS(type);
  GtkWidgetClass *w = GTK_WIDGET_CLASS(type);
  c->child_type = split_child;
  c->add = split_add;
  c->remove = split_remove;
  c->forall = split_forall;
  w->get_preferred_width = split_request_width;
  w->get_preferred_height = split_request_height;
  w->size_allocate = split_allocate;
}
static void split_init(Split *split) {
  gtk_widget_set_has_window(GTK_WIDGET(split), FALSE);
}
static void save_preferences(void);
static GKeyFile *preferences;
static void load_preview(void);
static void choose_pane(int width) {
  Widget *left = panels[0].box, *right = right_pane();
  chosen_pane = width;
  if (width)
    chosen_pane = pane_width(left, right, gtk_widget_get_allocated_width(views));
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++)
    move_to(panels[i].body, AT_REST, 0);
  move_to(viewer.body, AT_REST, 0);
  gtk_widget_queue_resize(views);
}
static void keep_pane(void) {
  g_key_file_set_integer(preferences, "window", "pane", chosen_pane);
  save_preferences();
  replace(&viewer.shown, "", 0);
  if (viewer.kind == PREVIEW)
    load_preview();
}
static gboolean divider_event(Widget *w, GdkEvent *event, gpointer unused) {
  static double grabbed_at;
  static int width;
  static gboolean held;
  if (event->type == GDK_ENTER_NOTIFY) {
    gtk_widget_set_state_flags(w, GTK_STATE_FLAG_PRELIGHT, FALSE);
  } else if (event->type == GDK_LEAVE_NOTIFY) {
    gtk_widget_unset_state_flags(w, GTK_STATE_FLAG_PRELIGHT);
  } else if (event->type == GDK_2BUTTON_PRESS && event->button.button == 1) {
    held = FALSE;
    gtk_widget_unset_state_flags(w, GTK_STATE_FLAG_ACTIVE);
    choose_pane(0);
    keep_pane();
  } else if (event->type == GDK_BUTTON_PRESS && event->button.button == 1) {
    held = TRUE;
    grabbed_at = event->button.x_root;
    width = gtk_widget_get_allocated_width(right_pane());
    gtk_widget_set_state_flags(w, GTK_STATE_FLAG_ACTIVE, FALSE);
  } else if (event->type == GDK_MOTION_NOTIFY && held) {
    choose_pane(MAX(1, width - (int)round(event->motion.x_root - grabbed_at)));
  } else if ((event->type == GDK_BUTTON_RELEASE && event->button.button == 1) || event->type == GDK_GRAB_BROKEN) {
    if (held && gtk_widget_get_allocated_width(right_pane()) != width)
      keep_pane();
    held = FALSE;
    gtk_widget_unset_state_flags(w, GTK_STATE_FLAG_ACTIVE);
  } else if (event->type == GDK_KEY_PRESS &&
             (event->key.keyval == GDK_KEY_Left || event->key.keyval == GDK_KEY_Right)) {
    int step = event->key.keyval == GDK_KEY_Left ? PANE_STEP : -PANE_STEP;
    choose_pane(MAX(1, gtk_widget_get_allocated_width(right_pane()) + step));
    keep_pane();
  } else {
    return FALSE;
  }
  return TRUE;
}
static void show_resize_cursor(Widget *w, gpointer unused) {
  g_autoptr(GdkCursor) cursor = gdk_cursor_new_from_name(gtk_widget_get_display(w), "col-resize");
  gdk_window_set_cursor(gtk_widget_get_window(w), cursor);
}
static Widget *new_divider(void) {
  Widget *w = gtk_event_box_new(), *edge = box(GTK_ORIENTATION_VERTICAL, 0);
  style(w, "divider");
  style(edge, "edge");
  gtk_widget_set_size_request(edge, 1, -1);
  gtk_widget_set_halign(edge, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request(w, DIVIDER_WIDTH, -1);
  gtk_container_add(GTK_CONTAINER(w), edge);
  gtk_widget_set_can_focus(w, TRUE);
  accessible_name(w, "Resize panes");
  atk_object_set_role(gtk_widget_get_accessible(w), ATK_ROLE_SEPARATOR);
  gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK |
                               GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_KEY_PRESS_MASK);
  g_signal_connect(w, "event", G_CALLBACK(divider_event), NULL);
  g_signal_connect(w, "realize", G_CALLBACK(show_resize_cursor), NULL);
  return w;
}
static int width_without_shadow(void) {
  return gtk_widget_get_allocated_width(stage);
}
static void place_controls(gboolean narrow, gboolean open) {
  guint last = viewer.kind ? 3 : has_side ? 2 : 1;
  guint left = open ? 0 : narrow ? last : 1;
  guint right = narrow && open ? 0 : last;
  for (guint i = 0; i < G_N_ELEMENTS(controls); i++) {
    gtk_widget_set_visible(controls[i][0], i == left);
    gtk_widget_set_visible(controls[i][1], i == right);
  }
}
static void arrange(gboolean animate) {
  int width = width_without_shadow();
  gboolean narrow = width < NARROW, two = has_side || viewer.kind;
  gboolean open = sidebar_choice == SIDEBAR_OPEN ||
                  (sidebar_choice == SIDEBAR_AUTO && !narrow &&
                   (!two || width > 1180));
  gboolean talk = !(narrow && open), had_two = gtk_widget_get_mapped(panels[1].box) || gtk_widget_get_mapped(viewer.box);
  double beside = two && had_two ? 0 : PANE_TRAVEL;
  struct {
    Widget *region, *body;
    gboolean show, had;
    double side;
  } regions[] = {{sidebar, roster, open, FALSE, -PANE_TRAVEL},
                 {panels[0].box, panels[0].body, talk && !(narrow && two), FALSE,
                  gtk_widget_get_mapped(sidebar) ? PANE_TRAVEL : -PANE_TRAVEL},
                 {panels[1].box, panels[1].body, talk && has_side && !viewer.kind, FALSE, beside},
                 {viewer.box, viewer.body, talk && viewer.kind != NOTHING, FALSE, beside}};
  gboolean changed = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(regions); i++) {
    regions[i].had = gtk_widget_get_mapped(regions[i].region);
    changed |= regions[i].had != regions[i].show;
  }
  animate = animate && changed;
  if (animate && regions[0].had && !open && !narrow)
    leave_ghost(roster, motion(roster)->at.alpha, -PANE_TRAVEL, 0, EXIT_MS, FALSE);
  gboolean replaced = regions[2].show || regions[3].show;
  for (guint i = 2; animate && !narrow && i < G_N_ELEMENTS(regions); i++)
    if (regions[i].had && !regions[i].show)
      leave_ghost(regions[i].body, motion(regions[i].body)->at.alpha, replaced ? 0 : PANE_TRAVEL, 0, EXIT_MS, !replaced);
  gtk_widget_set_hexpand(sidebar, narrow);
  set_class(sidebar, "beside", !narrow);
  gtk_widget_set_visible(sidebar, open);
  gtk_widget_set_visible(views, talk);
  gtk_widget_set_visible(panels[0].box, !(narrow && two));
  gtk_widget_set_visible(panels[1].box, has_side && !viewer.kind);
  gtk_widget_set_visible(viewer.box, viewer.kind != NOTHING);
  gtk_widget_set_visible(divider, two && !narrow);
  gtk_widget_set_visible(show_sidebar, !open);
  for (guint i = 0; animate && i < G_N_ELEMENTS(regions); i++)
    if (!regions[i].had && regions[i].show)
      enter_from(regions[i].body, (Pose){regions[i].side, 0, 0}, ENTER_MS);
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++)
    panels[i].gliding |= animate && regions[i + 1].had && regions[i + 1].show;
  place_controls(narrow, open);
}
static void update_layout(void) {
  arrange(lively());
}
static gboolean layout_later(gpointer unused) {
  arrange(FALSE);
  return G_SOURCE_REMOVE;
}
static void window_resize(Widget *w, GtkAllocation *area, gpointer unused) {
  static int width, height;
  gboolean rearranges = width != area->width;
  if (!rearranges && height == area->height)
    return;
  width = area->width;
  height = area->height;
  if (show_anyway) {
    arrange(FALSE);
    show_new_size();
  } else if (rearranges) {
    g_idle_add(layout_later, NULL);
  }
}
static void leave_sidebar(void) {
  if (sidebar_choice == SIDEBAR_OPEN)
    sidebar_choice = SIDEBAR_AUTO;
}
static void switch_bot(Widget *w, void *id) {
  guint next = GPOINTER_TO_UINT(id);
  leave_sidebar();
  if (selected != next || width_without_shadow() < NARROW) {
    selected = next;
    side = 0;
    viewer.kind = NOTHING;
    redraw();
  }
  update_layout();
  gtk_widget_grab_focus(panels[0].entry);
}
static void switch_side(Widget *w, void *id) {
  side = GPOINTER_TO_UINT(id);
  viewer.kind = NOTHING;
  leave_sidebar();
  redraw();
  update_layout();
  gtk_widget_grab_focus(panels[side != 0].entry);
}
/* A thread inside another returns to it. */
static void leave_side(Widget *w, void *unused) {
  switch_side(w, GUINT_TO_POINTER(panels[1].back));
}
/* Commands print for a terminal. Drop colours and cursor moves, and keep the last of each rewritten line. */
static void add_plain(GString *out, const char *text, size_t n) {
  size_t line = out->len;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = text[i];
    if (c == 27 && i + 1 < n && text[i + 1] == '[') {
      for (i += 2; i < n && !(text[i] >= '@' && text[i] <= '~'); i++) {}
    } else if (c == 27 && i + 1 < n && text[i + 1] == ']') {
      for (i += 2; i < n && text[i] != 7 && !(text[i] == 27 && i + 1 < n && text[i + 1] == '\\'); i++) {}
      i += i < n && text[i] == 27;
    } else if (c == 27) {
      i++;
    } else if (c == '\r') {
      if (i + 1 < n && text[i + 1] != '\n')
        g_string_truncate(out, line);
    } else if (c == '\n' || c == '\t' || c >= 32) {
      g_string_append_c(out, c);
      if (c == '\n')
        line = out->len;
    }
  }
}
static void view_text(const char *text) {
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(viewer.text));
  gtk_text_buffer_set_text(buffer, text, -1);
}
static Widget *timeline_view(void);
static void view_only(Widget *shown) {
  gboolean inside = gtk_container_get_focus_child(GTK_CONTAINER(viewer.box)) != NULL;
  Widget *all[] = {viewer.text, viewer.image, viewer.note, timeline_view()};
  for (guint i = 0; i < G_N_ELEMENTS(all); i++)
    gtk_widget_set_visible(all[i], all[i] == shown);
  if (inside && !gtk_window_get_focus(GTK_WINDOW(window)))
    gtk_widget_grab_focus(viewer.close);
}
static void view_note(const char *text) {
  gtk_label_set_text(GTK_LABEL(viewer.note), text);
  view_only(viewer.note);
}
/* Reads the file as it is now. It can change while it is open, so this runs again on every update. */
static void load_preview(void) {
  GStatBuf there;
  gboolean exists = !g_stat(viewer.path, &there);
  gint64 changed = exists ? (gint64)there.st_mtime : -1, size = exists ? (gint64)there.st_size : -1;
  if (viewer.shown && !strcmp(viewer.shown, viewer.path) && viewer.changed == changed && viewer.size == size)
    return;
  replace(&viewer.shown, viewer.path, strlen(viewer.path));
  viewer.changed = changed;
  viewer.size = size;
  if (!exists) {
    view_note("This file is no longer there.");
    return;
  }
  if (!S_ISREG(there.st_mode)) {
    view_note("This file can’t be shown.");
    return;
  }
  g_autofree char *type = g_content_type_guess(viewer.path, NULL, 0, NULL);
  if (g_str_has_prefix(type, "image/") && size <= 32 * 1024 * 1024) {
    int width, height;
    int all = gtk_widget_get_allocated_width(views);
    int room = (gtk_widget_get_visible(divider) ? pane_width(panels[0].box, viewer.box, all) : all) - 32;
    if (gdk_pixbuf_get_file_info(viewer.path, &width, &height) && width > 0 && height > 0) {
      int scale = gtk_widget_get_scale_factor(window);
      g_autoptr(GdkPixbuf) art = gdk_pixbuf_new_from_file_at_size(
          viewer.path, MIN(width, room * scale), MIN(height, 4096), NULL);
      if (art) {
        cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(art, scale, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(viewer.image), surface);
        cairo_surface_destroy(surface);
        view_only(viewer.image);
        return;
      }
    }
  }
  g_autofree char *text = NULL;
  gsize length;
  if (size > 1024 * 1024)
    view_note("This file is too large to show.");
  else if (!g_file_get_contents(viewer.path, &text, &length, NULL) || !g_utf8_validate(text, length, NULL))
    view_note("This file can’t be shown.");
  else {
    view_text(text);
    view_only(viewer.text);
  }
}
typedef struct {
  char *id;
  gint64 at;
  Widget *box, *button, *icon, *label, *result, *when, *detail;
} Step;
typedef struct {
  guint64 id;
  gint64 at;
  Widget *box, *button, *title, *when, *steps;
  GPtrArray *rows;
  guint filled;
  gboolean busy;
} Work;
enum { REFRESH_AGES_S = 30, SHORTEST_UNFOLD_MS = 120, ROOM_BELOW = 8 };
static struct {
  Widget *list, *scroll;
  GPtrArray *work;
  Work *now;
  guint filled, clock;
  gboolean follows, settled;
} timeline;
static struct {
  Widget *body;
  cairo_surface_t *leaving;
  double gap, from, scrolled;
  int left, top, height, length;
  gint64 started;
  guint tick;
  gboolean opening;
} fold;
static void end_fold(void) {
  if (fold.tick)
    gtk_widget_remove_tick_callback(timeline.list, fold.tick);
  fold.tick = 0;
  g_clear_pointer(&fold.leaving, cairo_surface_destroy);
  g_clear_weak_pointer(&fold.body);
  gtk_widget_queue_draw(timeline.list);
}
static gboolean draw_fold(Widget *list, cairo_t *cr, gpointer unused) {
  int top = fold.top, left, width = gtk_widget_get_allocated_width(list), height = gtk_widget_get_allocated_height(list);
  if (!fold.tick || !fold.body ||
      (fold.opening && !gtk_widget_translate_coordinates(fold.body, list, 0, 0, &left, &top)))
    return FALSE;
  double offset = fold.opening ? fold.gap - fold.height : fold.gap;
  double seam = top + (fold.opening ? fold.height : 0);
  void (*draw)(Widget *, cairo_t *) = (void *)GTK_WIDGET_GET_CLASS(list)->draw;
  if (!fold.opening && fold.from > 0)
    cairo_translate(cr, 0, -round(fold.scrolled * fold.gap / fold.from));
  cairo_save(cr);
  cairo_rectangle(cr, 0, 0, width, MIN(seam, seam + offset));
  cairo_clip(cr);
  draw(list, cr);
  cairo_restore(cr);
  if (fold.leaving) {
    cairo_save(cr);
    cairo_rectangle(cr, 0, top, width, fold.gap);
    cairo_clip(cr);
    cairo_set_source_surface(cr, fold.leaving, fold.left, top);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  cairo_save(cr);
  cairo_rectangle(cr, 0, seam + offset, width, height - seam + fabs(offset));
  cairo_clip(cr);
  cairo_translate(cr, 0, round(offset));
  draw(list, cr);
  cairo_restore(cr);
  return TRUE;
}
static gboolean advance_fold(Widget *list, GdkFrameClock *clock, gpointer unused) {
  double t = progress_at(&fold.started, clock, fold.length);
  if (!fold.body || t >= 1) {
    fold.tick = 0;
    end_fold();
    return G_SOURCE_REMOVE;
  }
  if (fold.opening)
    fold.height = gtk_widget_get_allocated_height(fold.body);
  fold.gap = fold.from + ((fold.opening ? fold.height : 0) - fold.from) * ease_out(t);
  gtk_widget_queue_draw(list);
  return G_SOURCE_CONTINUE;
}
static void picture_leaving(Widget *body) {
  int width = gtk_widget_get_allocated_width(body), scale = gtk_widget_get_scale_factor(body);
  int seen = MIN(fold.height, gtk_widget_get_allocated_height(timeline.scroll));
  fold.leaving = gdk_window_create_similar_image_surface(
      gtk_widget_get_window(window), CAIRO_FORMAT_ARGB32, width * scale, MAX(1, seen) * scale, scale);
  cairo_t *cr = cairo_create(fold.leaving);
  gtk_widget_draw(body, cr);
  cairo_destroy(cr);
}
static void show_all_of(Widget *body, Widget *heading, gboolean animate) {
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(timeline.scroll));
  int left, top, heading_top;
  if (!gtk_widget_translate_coordinates(body, timeline.list, 0, 0, &left, &top) ||
      !gtk_widget_translate_coordinates(heading, timeline.list, 0, 0, &left, &heading_top))
    return;
  double at = gtk_adjustment_get_value(a), page = gtk_adjustment_get_page_size(a);
  double below = top + gtk_widget_get_allocated_height(body) + ROOM_BELOW - at - page;
  double to = at + MIN(below, heading_top - at);
  if (to <= at)
    return;
  if (animate)
    glide_to(timeline.scroll, to);
  else
    gtk_adjustment_set_value(a, to);
}
static void unfold(Widget *body, Widget *heading, gboolean open) {
  if (gtk_widget_get_visible(body) == open)
    return;
  gboolean turned_back = fold.tick && fold.body == body, animate = lively();
  double gap = turned_back ? fold.gap : open ? 0 : gtk_widget_get_allocated_height(body);
  end_fold();
  timeline.follows = FALSE;
  fold.opening = open;
  if (!open) {
    fold.height = gtk_widget_get_allocated_height(body);
    gtk_widget_translate_coordinates(body, timeline.list, 0, 0, &fold.left, &fold.top);
    if (animate)
      picture_leaving(body);
  }
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(timeline.scroll));
  double before = gtk_adjustment_get_value(a);
  gtk_widget_set_visible(body, open);
  finish_layout();
  fold.scrolled = before - gtk_adjustment_get_value(a);
  if (open) {
    fold.height = gtk_widget_get_allocated_height(body);
    show_all_of(body, heading, animate);
  }
  if (!animate)
    return;
  g_set_weak_pointer(&fold.body, body);
  fold.gap = fold.from = gap;
  fold.started = 0;
  fold.length = CLAMP(fabs((open ? fold.height : 0) - gap), SHORTEST_UNFOLD_MS, ENTER_MS);
  fold.tick = gtk_widget_add_tick_callback(timeline.list, advance_fold, NULL, NULL);
}
static void tell_expanded(Widget *button, gboolean open) {
  atk_object_notify_state_change(gtk_widget_get_accessible(button), ATK_STATE_EXPANDED, open);
}
static void toggle_step(Widget *w, Step *step) {
  gboolean open = !gtk_widget_get_visible(step->detail);
  unfold(step->detail, step->button, open);
  tell_expanded(w, open);
}
static void toggle_work(Widget *w, Work *work) {
  gboolean open = !gtk_widget_get_visible(work->steps);
  set_class(work->button, "closed", !open);
  unfold(work->steps, work->button, open);
  tell_expanded(w, open);
}
static char *age(gint64 at) {
  gint64 now = g_get_real_time() / G_USEC_PER_SEC, minutes = MAX(0, now - at) / 60;
  if (at <= 0)
    return g_strdup("");
  if (minutes < 1)
    return g_strdup("now");
  if (minutes < 60)
    return g_strdup_printf("%dm", (int)minutes);
  if (minutes < 24 * 60)
    return g_strdup_printf("%dh", (int)(minutes / 60));
  if (minutes < 7 * 24 * 60)
    return g_strdup_printf("%dd", (int)(minutes / (24 * 60)));
  g_autoptr(GDateTime) then = g_date_time_new_from_unix_local(at);
  return g_date_time_format(then, "%-d %b");
}
static void set_age(Widget *when, gint64 at) {
  g_autofree char *text = age(at);
  set(when, text, strlen(text));
  g_autoptr(GDateTime) then = at > 0 ? g_date_time_new_from_unix_local(at) : NULL;
  g_autofree char *exact = then ? g_date_time_format(then, "%-d %B, %H:%M") : NULL;
  gtk_widget_set_tooltip_text(when, exact);
}
static void show_work_age(Work *work) {
  if (work->busy)
    set(work->when, "Working…", strlen("Working…"));
  else
    set_age(work->when, work->at);
  g_autofree char *above = age(work->busy ? 0 : work->at);
  for (guint i = 0; i < work->rows->len; i++) {
    Step *step = g_ptr_array_index(work->rows, i);
    g_autofree char *now = age(step->at);
    set_age(step->when, step->at);
    gtk_widget_set_visible(step->when, strcmp(above, now) != 0);
    replace(&above, now, strlen(now));
  }
}
static gboolean refresh_ages(gpointer unused) {
  if (viewer.kind != ACTIVITY) {
    timeline.clock = 0;
    return G_SOURCE_REMOVE;
  }
  for (guint i = 0; i < timeline.work->len; i++)
    show_work_age(g_ptr_array_index(timeline.work, i));
  return G_SOURCE_CONTINUE;
}
static void free_step(gpointer data) {
  Step *step = data;
  gtk_widget_destroy(step->box);
  g_free(step->id);
  g_free(step);
}
static void free_work(gpointer data) {
  Work *work = data;
  g_ptr_array_unref(work->rows);
  gtk_widget_destroy(work->box);
  g_free(work);
}
static Widget *timeline_button(Widget *icon, Widget *name, Widget *result, Widget *when) {
  Widget *w = gtk_button_new(), *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  style(w, "step");
  gtk_label_set_xalign(GTK_LABEL(name), 0);
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode(GTK_LABEL(name), TRUE);
  add(line, icon, 0);
  add(line, name, 1);
  if (result)
    add(line, result, 0);
  add(line, when, 0);
  gtk_container_add(GTK_CONTAINER(w), line);
  return w;
}
static Work *new_work(guint64 id) {
  Work *work = g_new0(Work, 1);
  work->id = id;
  work->rows = g_ptr_array_new_with_free_func(free_step);
  work->box = box(GTK_ORIENTATION_VERTICAL, 0);
  Widget *caret = gtk_image_new_from_icon_name("bloody-caret-symbolic", GTK_ICON_SIZE_BUTTON);
  style(caret, "caret");
  work->title = label("", "label");
  work->when = label("", "muted");
  work->button = timeline_button(caret, work->title, NULL, work->when);
  style(work->button, "group");
  g_signal_connect(work->button, "clicked", G_CALLBACK(toggle_work), work);
  work->steps = box(GTK_ORIENTATION_VERTICAL, 0);
  style(work->steps, "steps");
  add(work->box, work->button, 0);
  add(work->box, work->steps, 0);
  add(timeline.list, work->box, 0);
  gtk_widget_show_all(work->box);
  return work;
}
static Step *new_step(Work *work, const char *id, size_t n) {
  Step *step = g_new0(Step, 1);
  step->id = g_strndup(id, n);
  step->box = box(GTK_ORIENTATION_VERTICAL, 0);
  step->icon = gtk_image_new();
  step->label = label("", "label");
  step->result = label("", "result");
  step->when = label("", "muted");
  step->button = timeline_button(step->icon, step->label, step->result, step->when);
  g_signal_connect(step->button, "clicked", G_CALLBACK(toggle_step), step);
  step->detail = selectable(wrapped("", "detail", -1));
  add(step->box, step->button, 0);
  add(step->box, step->detail, 0);
  add(work->steps, step->box, 0);
  gtk_widget_show_all(step->box);
  gtk_widget_hide(step->detail);
  if (timeline.settled && desktop_animates())
    enter_from(step->box, (Pose){0, 0, 0}, ENTER_MS);
  return step;
}
static gboolean shows_activity(void) {
  return viewer.kind == ACTIVITY && viewer.owner == current->index;
}
static void clear_timeline(void) {
  end_fold();
  timeline.now = NULL;
  timeline.settled = FALSE;
  g_ptr_array_set_size(timeline.work, 0);
}
static void finish_timeline(void) {
  if (timeline.filled < timeline.work->len)
    g_ptr_array_set_size(timeline.work, timeline.filled);
  for (guint i = 0; i < timeline.work->len; i++) {
    Work *work = g_ptr_array_index(timeline.work, i);
    if (work->filled < work->rows->len)
      g_ptr_array_set_size(work->rows, work->filled);
    show_work_age(work);
  }
  timeline.settled = TRUE;
}
static void timeline_bounds(GtkAdjustment *a, gpointer unused) {
  if (timeline.follows)
    gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
}
static void timeline_moved(GtkAdjustment *a, gpointer unused) {
  timeline.follows = !fold.tick &&
      gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) - gtk_adjustment_get_value(a) <= 24;
}
static void build_timeline(Widget *parent) {
  timeline.work = g_ptr_array_new_with_free_func(free_work);
  timeline.list = box(GTK_ORIENTATION_VERTICAL, 24);
  style(timeline.list, "timeline");
  g_signal_connect(timeline.list, "draw", G_CALLBACK(draw_fold), NULL);
  timeline.scroll = scroller("Activity");
  gtk_container_add(GTK_CONTAINER(timeline.scroll), timeline.list);
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(timeline.scroll));
  g_signal_connect(a, "changed", G_CALLBACK(timeline_bounds), NULL);
  g_signal_connect(a, "value-changed", G_CALLBACK(timeline_moved), NULL);
  add(parent, timeline.scroll, 1);
}
static Widget *timeline_view(void) {
  return timeline.scroll;
}
static void open_view(Widget *opener, guint owner, const char *path) {
  viewer.kind = path ? PREVIEW : ACTIVITY;
  viewer.owner = owner;
  g_set_weak_pointer(&viewer.opener, opener);
  view_text("");
  if (path) {
    g_autofree char *name = g_path_get_basename(path);
    replace(&viewer.shown, "", 0);
    replace(&viewer.path, path, strlen(path));
    gtk_label_set_text(GTK_LABEL(viewer.title), name);
  } else {
    gtk_label_set_text(GTK_LABEL(viewer.title), "Activity");
    clear_timeline();
    timeline.follows = TRUE;
    view_only(timeline.scroll);
    if (!timeline.clock)
      timeline.clock = g_timeout_add_seconds(REFRESH_AGES_S, refresh_ages, NULL);
  }
  accessible_name(viewer.text, gtk_label_get_text(GTK_LABEL(viewer.title)));
  leave_sidebar();
  update_layout();
  redraw();
  Widget *content = viewer.kind == ACTIVITY ? timeline.scroll : viewer.text;
  gtk_widget_grab_focus(gtk_widget_get_mapped(content) && gtk_widget_get_can_focus(content) ? content : viewer.close);
}
static void open_activity(Widget *w, Panel *p) {
  open_view(w, p->index, NULL);
}
static void leave_view(Widget *w, void *unused) {
  viewer.kind = NOTHING;
  update_layout();
  gboolean back = viewer.opener && gtk_widget_get_mapped(viewer.opener);
  gtk_widget_grab_focus(back ? viewer.opener : panels[has_side].entry);
  g_clear_weak_pointer(&viewer.opener);
}
static void toggle(Widget *w, void *data) {
  sidebar_choice = gtk_widget_get_visible(sidebar) ? SIDEBAR_CLOSED : SIDEBAR_OPEN;
  update_layout();
  /* The button that did this went with the sidebar, or came with it. */
  gtk_widget_grab_focus(gtk_widget_get_visible(sidebar) ? hide_sidebar : show_sidebar);
}
enum { TIME_TO_SEE_REQUEST_MS = 500 };
static gboolean aimed_at_an_earlier_request(Panel *p) {
  return g_get_monotonic_time() - p->asked_at < TIME_TO_SEE_REQUEST_MS * 1000;
}
static void on_decision(Widget *w, Panel *p) {
  if (!p->token || !*p->token || aimed_at_an_earlier_request(p))
    return;
  const char *answer = g_object_get_data(G_OBJECT(w), "answer");
  if (submit("answer", p->index, answer, "token", p->token)) {
    p->answered = TRUE;
    gtk_widget_set_sensitive(p->approval, FALSE);
  }
}
enum { TYPING_PAUSE_MS = 500 };
static void draft_changed(GtkTextBuffer *buffer, gpointer unused) {
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++)
    if (gtk_text_view_get_buffer(GTK_TEXT_VIEW(panels[i].entry)) == buffer)
      update_composer(&panels[i]);
}
static gboolean save_draft(gpointer data) {
  Conversation *chat = data;
  chat->save_timeout = 0;
  g_autofree char *text = buffer_text(chat->draft);
  if (!chat->pending && chat->saved && strcmp(text, chat->saved))
    submit("draft", chat->index, text, NULL, NULL);
  return G_SOURCE_REMOVE;
}
static void save_draft_soon(GtkTextBuffer *buffer, Conversation *chat) {
  if (chat->save_timeout)
    g_source_remove(chat->save_timeout);
  chat->save_timeout = g_timeout_add(TYPING_PAUSE_MS, save_draft, chat);
}
static void save_drafts(void) {
  GHashTableIter it;
  gpointer chat;
  g_hash_table_iter_init(&it, conversations);
  while (g_hash_table_iter_next(&it, NULL, &chat)) {
    if (((Conversation *)chat)->save_timeout) {
      g_source_remove(((Conversation *)chat)->save_timeout);
      save_draft(chat);
    }
  }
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
  save_draft_soon(chat->draft, chat);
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
/* Sheets are cards inside the window. Only the newest one shows. */
static Widget *shade;
static void forget_hover(Widget *button) {
  g_signal_emit_by_name(button, "leave");
}
static int sheet_width(void) {
  return MIN(400, gtk_widget_get_allocated_width(window) - 32);
}
static void sheet_clicked(Widget *w, Sheet *sheet) {
  forget_hover(w);
  respond(sheet, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "response")));
}
static void sheet_activated(GtkEntry *entry, Sheet *sheet) {
  if (gtk_widget_get_sensitive(sheet->ok))
    respond(sheet, GTK_RESPONSE_OK);
}
static gboolean shade_pressed(Widget *w, GdkEventButton *event, Sheet *sheet) {
  GtkAllocation card;
  gtk_widget_get_allocation(sheet->card, &card);
  if (event->x < card.x || event->x >= card.x + card.width ||
      event->y < card.y || event->y >= card.y + card.height)
    respond(sheet, GTK_RESPONSE_CANCEL);
  return TRUE;
}
static gboolean sheet_key(Widget *w, GdkEventKey *key, gpointer unused) {
  if (!sheets)
    return FALSE;
  Sheet *sheet = sheets->data;
  if (key->keyval == GDK_KEY_Escape) {
    respond(sheet, GTK_RESPONSE_CANCEL);
    return TRUE;
  }
  GtkDirectionType direction;
  switch (key->keyval) {
  case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab:
    direction = key->state & GDK_SHIFT_MASK ? GTK_DIR_TAB_BACKWARD : GTK_DIR_TAB_FORWARD;
    break;
  case GDK_KEY_Up: direction = GTK_DIR_UP; break;
  case GDK_KEY_Down: direction = GTK_DIR_DOWN; break;
  case GDK_KEY_Left: direction = GTK_DIR_LEFT; break;
  case GDK_KEY_Right: direction = GTK_DIR_RIGHT; break;
  default: return FALSE;
  }
  if (direction > GTK_DIR_TAB_BACKWARD) {
    /* Text and radio buttons use arrows themselves. Otherwise they move inside the sheet, never behind it. */
    if (!gtk_window_propagate_key_event(GTK_WINDOW(window), key))
      gtk_widget_child_focus(sheet->card, direction);
    return TRUE;
  }
  if (!gtk_widget_child_focus(sheet->card, direction)) {
    gtk_window_set_focus(GTK_WINDOW(window), NULL);
    gtk_widget_child_focus(sheet->card, direction);
  }
  return TRUE;
}
static Widget *sheet_button(Sheet *sheet, Widget *parent, const char *text,
                            const char *css, int response) {
  Widget *w = button(text, G_CALLBACK(sheet_clicked), sheet);
  g_object_set_data(G_OBJECT(w), "response", GINT_TO_POINTER(response));
  if (css)
    style(w, css);
  add(parent, w, 0);
  return w;
}
static Sheet *new_sheet(const char *name, const char *cancel, const char *ok) {
  Sheet *sheet = g_new0(Sheet, 1);
  sheet->loop = g_main_loop_new(NULL, FALSE);
  sheet->layer = gtk_event_box_new();
  style(sheet->layer, "clear");
  g_signal_connect(sheet->layer, "button-press-event", G_CALLBACK(shade_pressed), sheet);
  sheet->card = box(GTK_ORIENTATION_VERTICAL, 16);
  style(sheet->card, "card");
  gtk_widget_set_halign(sheet->card, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(sheet->card, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request(sheet->card, sheet_width(), -1);
  atk_object_set_role(gtk_widget_get_accessible(sheet->card), ATK_ROLE_DIALOG);
  accessible_name(sheet->card, name);
  sheet->body = box(GTK_ORIENTATION_VERTICAL, 16);
  sheet->actions = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *end = box(GTK_ORIENTATION_HORIZONTAL, 8);
  if (cancel)
    sheet->cancel = sheet_button(sheet, end, cancel, NULL, GTK_RESPONSE_CANCEL);
  if (ok)
    sheet->ok = sheet_button(sheet, end, ok, "primary", GTK_RESPONSE_OK);
  gtk_box_pack_end(GTK_BOX(sheet->actions), end, FALSE, FALSE, 0);
  add(sheet->card, sheet->body, 0);
  add(sheet->card, sheet->actions, 0);
  sheet->holder = box(GTK_ORIENTATION_VERTICAL, 0);
  add(sheet->holder, sheet->card, 1);
  gtk_container_add(GTK_CONTAINER(sheet->layer), sheet->holder);
  gtk_overlay_add_overlay(GTK_OVERLAY(stage), sheet->layer);
  return sheet;
}
static void shade_gone(Widget *w) {
  if (motion(w)->at.alpha == 0)
    gtk_widget_hide(w);
}
static void open_sheet(Sheet *sheet, Sheet *below) {
  int length = lively() ? ENTER_MS : 0;
  gboolean in_turn = gtk_widget_get_visible(shade);
  if (below)
    gtk_widget_hide(below->card);
  if (in_turn && last_ghost)
    gtk_widget_hide(last_ghost);
  if (!in_turn)
    motion(shade)->at.alpha = 0;
  gtk_widget_show(shade);
  move_to(shade, AT_REST, length);
  gtk_widget_show_all(sheet->layer);
  enter_from(sheet->holder, (Pose){0, SHEET_RISE, 0}, in_turn ? 0 : length);
}
static void close_sheet(Sheet *sheet, Sheet *below) {
  int length = lively() ? EXIT_MS : 0;
  if (!below)
    leave_ghost(sheet->card, motion(sheet->holder)->at.alpha, 0, SHEET_RISE, length, FALSE);
  gtk_widget_hide(sheet->layer);
  if (below)
    gtk_widget_show(below->card);
  else
    move_to(shade, (Pose){0, 0, 0}, length);
}
static int run_sheet(Sheet *sheet, Widget *focus) {
  if (!ready)
    return GTK_RESPONSE_CANCEL;
  Sheet *below = sheets ? sheets->data : NULL;
  Widget *before = gtk_window_get_focus(GTK_WINDOW(window));
  if (before)
    g_object_ref(before);
  sheets = g_list_prepend(sheets, sheet);
  open_sheet(sheet, below);
  gtk_grab_add(sheet->layer);
  if (!focus || !gtk_widget_get_visible(focus) || !gtk_widget_is_sensitive(focus))
    focus = sheet->cancel ? sheet->cancel : sheet->ok;
  gtk_widget_grab_focus(focus);
  g_main_loop_run(sheet->loop);
  gtk_grab_remove(sheet->layer);
  sheets = g_list_remove(sheets, sheet);
  close_sheet(sheet, below);
  if (before) {
    if (gtk_widget_get_mapped(before) && gtk_widget_is_sensitive(before))
      gtk_widget_grab_focus(before);
    g_object_unref(before);
  }
  return ready ? sheet->response : GTK_RESPONSE_CANCEL;
}
static void free_sheet(Sheet *sheet) {
  gtk_widget_destroy(sheet->layer);
  g_main_loop_unref(sheet->loop);
  g_free(sheet);
}
/* A control can go away while it has focus. The nearest one that is still there takes over, so focus is never nowhere. */
static Widget *last_region;
static gboolean keep_focus(gpointer unused) {
  if (gtk_window_get_focus(GTK_WINDOW(window)) || !gtk_widget_get_mapped(window))
    return G_SOURCE_REMOVE;
  if (sheets) {
    gtk_widget_child_focus(((Sheet *)sheets->data)->card, GTK_DIR_TAB_FORWARD);
    return G_SOURCE_REMOVE;
  }
  Widget *next[] = {last_region == viewer.box ? viewer.close : last_region == panels[1].box ? panels[1].entry :
                    last_region == sidebar ? hide_sidebar : panels[0].entry,
                    panels[0].entry, panels[1].entry, viewer.close, hide_sidebar};
  for (guint i = 0; i < G_N_ELEMENTS(next); i++)
    if (gtk_widget_get_mapped(next[i])) {
      gtk_widget_grab_focus(next[i]);
      break;
    }
  return G_SOURCE_REMOVE;
}
static void focus_moved(GtkWindow *w, Widget *now, gpointer unused) {
  Widget *regions[] = {sidebar, panels[0].box, panels[1].box, viewer.box};
  if (!now)
    g_idle_add(keep_focus, NULL);
  for (guint i = 0; now && i < G_N_ELEMENTS(regions); i++)
    if (gtk_widget_is_ancestor(now, regions[i]))
      last_region = regions[i];
}
static void remember_size(void);
/* Sheets run nested loops, so each has to finish before the window can go. */
static gboolean close_window(gpointer unused) {
  for (GList *l = sheets; l; l = l->next)
    respond(l->data, GTK_RESPONSE_CANCEL);
  if (sheets)
    return G_SOURCE_CONTINUE;
  remember_size();
  gtk_widget_destroy(window);
  return G_SOURCE_REMOVE;
}
static gboolean closing(Widget *w, GdkEvent *event, gpointer unused) {
  if (!sheets) {
    remember_size();
    save_drafts();
    return FALSE;
  }
  g_idle_add(close_window, NULL);
  return TRUE;
}
static gboolean confirm(const char *question, const char *detail, const char *verb) {
  Sheet *sheet = new_sheet(question, "Cancel", verb);
  gtk_box_set_spacing(GTK_BOX(sheet->body), 4);
  add(sheet->body, wrapped(question, "heading", 32), 0);
  add(sheet->body, wrapped(detail, "note", 32), 0);
  gboolean ok = run_sheet(sheet, sheet->cancel) == GTK_RESPONSE_OK;
  free_sheet(sheet);
  return ok;
}
static Widget *field(Widget *parent, const char *text, Widget *control) {
  Widget *column = box(GTK_ORIENTATION_VERTICAL, 4);
  Widget *name = label(text, "words");
  gtk_label_set_xalign(GTK_LABEL(name), 0);
  gtk_label_set_mnemonic_widget(GTK_LABEL(name), control);
  add(column, name, 0);
  add(column, control, 0);
  add(parent, column, 0);
  return column;
}
static Widget *text_area(const char *name, int height, Widget **scroll) {
  Widget *text = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(text), FALSE);
  accessible_name(text, name);
  *scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_widget_set_can_focus(*scroll, FALSE);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(*scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  ring(text, *scroll);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(*scroll), height + 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(text), 4);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(text), 4);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(text), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(text), 8);
  glide_wheel(*scroll);
  gtk_container_add(GTK_CONTAINER(*scroll), text);
  style(*scroll, "field");
  return text;
}
typedef struct {
  Widget *button, *face;
  guint look;
} Portrait;
static void show_portrait(Portrait *p, guint look) {
  p->look = look;
  set_look(p->face, look);
  g_autofree char *spoken = g_strdup_printf("Portrait, %s", portraits[look - 1]);
  accessible_name(p->button, spoken);
}
static void pick_portrait(Portrait *p) {
  Sheet *sheet = new_sheet("Portrait", "Cancel", NULL);
  Widget *grid = gtk_grid_new(), *focus = NULL;
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  add(sheet->body, wrapped("Portrait", "heading", 40), 0);
  for (guint i = 0; i < G_N_ELEMENTS(portraits); i++) {
    Widget *face = imp_new(48), *holder = box(GTK_ORIENTATION_HORIZONTAL, 0);
    Widget *w = sheet_button(sheet, holder, "", "portrait", i + 1);
    gtk_container_remove(GTK_CONTAINER(w), gtk_bin_get_child(GTK_BIN(w)));
    set_look(face, i + 1);
    gtk_widget_set_tooltip_text(w, portraits[i]);
    gtk_container_add(GTK_CONTAINER(w), face);
    accessible_name(w, portraits[i]);
    set_class(w, "selected", p->look == i + 1);
    if (p->look == i + 1)
      focus = w;
    gtk_box_set_child_packing(GTK_BOX(holder), w, TRUE, TRUE, 0, GTK_PACK_START);
    gtk_grid_attach(GTK_GRID(grid), holder, i % 4, i / 4, 1, 1);
  }
  add(sheet->body, grid, 0);
  int picked = run_sheet(sheet, focus);
  if (picked > 0)
    show_portrait(p, picked);
  free_sheet(sheet);
}
static void portrait_button(Portrait *p, Sheet *sheet, Widget *parent, int size, int response) {
  p->button = sheet_button(sheet, parent, "", "portrait", response);
  p->face = imp_new(size);
  gtk_container_remove(GTK_CONTAINER(p->button), gtk_bin_get_child(GTK_BIN(p->button)));
  gtk_container_add(GTK_CONTAINER(p->button), p->face);
}
static Widget *detail_scroll(const char *name, Widget *child, int height) {
  Widget *w = scroller(name);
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
      !confirm("Forget this memory?",
               "Conversations that used it will need a fresh session.", "Forget"))
    return;
  if (owner_active || pending_settings)
    return;
  struct json_object *o = request("forget", owner, "");
  json_object_object_add(o, "id", json_object_new_uint64(id));
  send_request(o);
}
static gboolean show_focus(gpointer unused) {
  Widget *focus = gtk_window_get_focus(GTK_WINDOW(window));
  Widget *view = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_VIEWPORT) : NULL;
  if (view)
    gtk_container_set_focus_child(GTK_CONTAINER(view), gtk_bin_get_child(GTK_BIN(view)));
  return G_SOURCE_REMOVE;
}
/* A rebuilt list has no layout yet when focus moves into it, so scroll to it once it has. */
static void memory_laid_out(Widget *list, GtkAllocation *area, gpointer unused) {
  g_signal_handlers_disconnect_by_func(list, memory_laid_out, NULL);
  g_idle_add(show_focus, NULL);
}
static void fill_memory(void) {
  /* Forgetting one rebuilds the list, so the next one takes its place. */
  Widget *had = gtk_window_get_focus(GTK_WINDOW(window)), *next = NULL;
  guint at = G_MAXUINT;
  if (had && gtk_widget_is_ancestor(had, memory_list))
    at = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(had), "place"));
  clear(memory_list);
  gboolean idle = !owner_active && !pending_settings;
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    Widget *row = box(GTK_ORIENTATION_HORIZONTAL, 8);
    g_autofree char *words = m->always ? g_strdup_printf("%s (every conversation)", m->text) : g_strdup(m->text);
    add(row, selectable(wrapped(words, "words", 40)), 1);
    Widget *remove = button("Forget", G_CALLBACK(forget), NULL);
      g_autofree char *spoken = g_strdup_printf("Forget %s", m->text);
    accessible_name(remove, spoken);
    g_object_set_data(G_OBJECT(remove), "place", GUINT_TO_POINTER(i));
    if (!next || i <= at)
      next = remove;
    uint64_t *id = g_new(uint64_t, 1);
    *id = m->id;
    g_object_set_data_full(G_OBJECT(remove), "memory-id", id, g_free);
    gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
    gtk_widget_set_sensitive(remove, idle);
    add(row, remove, 0);
    add(memory_list, row, 0);
  }
  gtk_widget_show_all(memory_list);
  fit_height(memory_list, sheet_width() - 16, 320);
  gtk_widget_set_sensitive(memory_add, memories->len < 64 - memory_reserved);
  if (at != G_MAXUINT) {
    gtk_widget_grab_focus(next && idle ? next : memory_add);
    g_signal_handlers_disconnect_by_func(memory_list, memory_laid_out, NULL);
    g_signal_connect_after(memory_list, "size-allocate", G_CALLBACK(memory_laid_out), NULL);
  }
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
static void edit_memory(GtkTextBuffer *buffer, Sheet *sheet) {
  g_autofree char *text = buffer_text(buffer);
  gtk_widget_set_sensitive(sheet->ok,
                           strlen(text) <= (size_t)MEMORY_BYTES && has_text(text));
}
static void remember(void) {
  Sheet *sheet = new_sheet("Add memory", "Cancel", "Save");
  Widget *scroll, *text = text_area("Memory", 96, &scroll), *always = NULL;
  add(sheet->body, wrapped("Add memory", "heading", 40), 0);
  add(sheet->body, scroll, 0);
  guint pinned = 0;
  for (guint i = 0; i < memories->len; i++) {
    Memory *m = g_ptr_array_index(memories, i);
    if (m->always)
      pinned++;
  }
  if (pinned < 4 - memory_reserved) {
    always = gtk_check_button_new_with_label("Use in every conversation");
    add(sheet->body, always, 0);
  }
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
  g_signal_connect(buffer, "insert-text", G_CALLBACK(limit_memory), NULL);
  g_signal_connect(buffer, "changed", G_CALLBACK(edit_memory), sheet);
  edit_memory(buffer, sheet);
  if (run_sheet(sheet, text) == GTK_RESPONSE_OK) {
    g_autofree char *memory = buffer_text(buffer);
    struct json_object *o = request("remember", selected, memory);
    json_object_object_add(o, "always", json_object_new_boolean(
        always && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(always))));
    send_request(o);
  }
  free_sheet(sheet);
}
static void show_memory(void) {
  Sheet *sheet = new_sheet("Memory", NULL, "Done");
  add(sheet->body, wrapped("Memory", "heading", 40), 0);
  memory_list = box(GTK_ORIENTATION_VERTICAL, 8);
  add(sheet->body, detail_scroll("Memory", memory_list, 320), 0);
  memory_add = sheet_button(sheet, sheet->actions, "Add memory", NULL, GTK_RESPONSE_APPLY);
  fill_memory();
  while (run_sheet(sheet, sheet->ok) == GTK_RESPONSE_APPLY)
    remember();
  free_sheet(sheet);
  memory_list = memory_add = NULL;
}
static void free_schedule(gpointer data) {
  Schedule *s = data;
  g_free(s->title);
  g_free(s->task);
  g_free(s->cadence);
  g_free(s->next);
  g_ptr_array_unref(s->runs);
  g_free(s);
}
/* The open schedule sheet. It follows the schedule while it is up. */
static struct {
  guint64 id;
  guint owner;
  Widget *runs, *pause, *run, *stop;
  char *shown;
} watched;
static Schedule *watched_schedule(void) {
  if (selected != watched.owner || !watched.id || watched.id > schedules->len)
    return NULL;
  return g_ptr_array_index(schedules, watched.id - 1);
}
static void sheet_line(Widget *parent, const char *left, const char *right, gboolean title) {
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 12);
  Widget *name = label(left, title ? "title" : "label"), *value = label(right, "muted");
  gtk_label_set_xalign(GTK_LABEL(name), 0);
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  add(line, name, 1);
  add(line, value, 0);
  style(line, "line");
  add(parent, line, 0);
}
static void fill_schedule(void) {
  Schedule *s = watched_schedule();
  if (!s)
    return;
  GString *look = g_string_new(NULL);
  g_string_printf(look, "%s|%d%d", s->next, s->paused, s->stopped);
  for (guint i = 0; i < s->runs->len; i++)
    g_string_append_printf(look, "|%s", (char *)g_ptr_array_index(s->runs, i));
  if (!watched.shown || strcmp(watched.shown, look->str)) {
    replace(&watched.shown, look->str, look->len);
    clear(watched.runs);
    sheet_line(watched.runs, s->cadence, s->stopped ? "Stopped" : s->paused ? "Paused" : "", FALSE);
    if (!s->stopped && !s->paused)
      sheet_line(watched.runs, s->next, "Next", FALSE);
    for (guint i = s->runs->len; i >= 2; i -= 2)
      sheet_line(watched.runs, g_ptr_array_index(s->runs, i - 2), g_ptr_array_index(s->runs, i - 1), FALSE);
    gtk_widget_show_all(watched.runs);
    fit_height(watched.runs, sheet_width() - 16, 240);
  }
  g_string_free(look, TRUE);
  gtk_button_set_label(GTK_BUTTON(watched.pause), s->paused ? "Resume" : "Pause");
  gtk_widget_set_visible(watched.pause, !s->stopped);
  gtk_widget_set_visible(watched.stop, !s->stopped);
  gtk_widget_set_sensitive(watched.run, panels[0].enabled && !panels[0].busy && !s->running);
}
static void schedule_action(const char *action) {
  struct json_object *o = request("schedule", watched.owner, action);
  json_object_object_add(o, "id", json_object_new_uint64(watched.id));
  send_request(o);
}
static void show_schedule(guint64 id) {
  enum { PAUSE = 1, STOP, RUN };
  if (!ready || !id || id > schedules->len || watched.id)
    return;
  watched.id = id;
  watched.owner = selected;
  Schedule *s = watched_schedule();
  Sheet *sheet = new_sheet(s->title, NULL, "Done");
  add(sheet->body, wrapped(s->title, "heading", 40), 0);
  Widget *task = selectable(wrapped(s->task, "words", 40));
  add(sheet->body, detail_scroll("Task", task, 160), 0);
  gtk_widget_show(task);
  fit_height(task, sheet_width() - 16, 160);
  watched.runs = box(GTK_ORIENTATION_VERTICAL, 0);
  add(sheet->body, detail_scroll("Runs", watched.runs, 240), 0);
  watched.pause = sheet_button(sheet, sheet->actions, "Pause", NULL, PAUSE);
  watched.stop = sheet_button(sheet, sheet->actions, "Stop", NULL, STOP);
  watched.run = sheet_button(sheet, sheet->actions, "Run now", NULL, RUN);
  gtk_widget_set_no_show_all(watched.pause, TRUE);
  gtk_widget_set_no_show_all(watched.stop, TRUE);
  fill_schedule();
  schedules_changed = fill_schedule;
  int response;
  Widget *at = sheet->ok;
  while ((response = run_sheet(sheet, at)) >= PAUSE && ready) {
    at = response == PAUSE ? watched.pause : response == STOP ? watched.stop : watched.run;
    s = watched_schedule();
    if (!s)
      break;
    if (response == PAUSE)
      schedule_action(s->paused ? "resume" : "pause");
    else if (response == RUN)
      schedule_action("run");
    else if (confirm("Stop this schedule?", "It won’t run again.", "Stop"))
      schedule_action("stop");
  }
  schedules_changed = NULL;
  free_sheet(sheet);
  g_clear_pointer(&watched.shown, g_free);
  memset(&watched, 0, sizeof watched);
}
static void free_limit(gpointer data) {
  Limit *l = data;
  g_free(l->name);
  g_free(l);
}
static char *limit_name(const Limit *l) {
  g_autofree char *span = NULL;
  if (l->minutes > 24 * 60 && l->minutes % (24 * 60) == 0)
    span = g_strdup_printf("%u days", l->minutes / (24 * 60));
  else if (l->minutes && l->minutes % 60 == 0)
    span = g_strdup_printf(l->minutes == 60 ? "%u hour" : "%u hours", l->minutes / 60);
  else if (l->minutes)
    span = g_strdup_printf("%u minutes", l->minutes);
  if (span && *l->name)
    return g_strdup_printf("%s, %s", l->name, span);
  return g_strdup(span ? span : *l->name ? l->name : "Limit");
}
static char *reset_time(gint64 at) {
  g_autoptr(GDateTime) now = g_date_time_new_now_local();
  g_autoptr(GDateTime) then = at > 0 ? g_date_time_new_from_unix_local(at) : NULL;
  if (!then || g_date_time_compare(then, now) <= 0)
    return NULL;
  gboolean today = g_date_time_get_year(now) == g_date_time_get_year(then) &&
                   g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(then);
  gboolean week = g_date_time_difference(then, now) < 6 * G_TIME_SPAN_DAY;
  return g_date_time_format(then, today ? "resets at %H:%M"
                                        : week ? "resets %A at %H:%M" : "resets %-d %B");
}
enum { NEARLY_USED_UP = 10, LEAST_RED = 2, TALLEST_USAGE = 480, AROUND_USAGE = 200 };
static int usage_height(void) {
  return CLAMP(gtk_widget_get_allocated_height(window) - AROUND_USAGE, AROUND_USAGE, TALLEST_USAGE);
}
static void add_limit(Widget *section, const Limit *l, GtkSizeGroup *times) {
  g_autofree char *name = limit_name(l), *when = reset_time(l->resets_at);
  g_autofree char *left = g_strdup_printf("%u%% left", l->left);
  Widget *limit = box(GTK_ORIENTATION_VERTICAL, 0);
  style(limit, "limit");
  add(section, limit, 0);
  sheet_line(limit, name, left, FALSE);
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 12), *bar = gtk_progress_bar_new(), *time = label(when ? when : "", "muted");
  gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), MAX(l->left, LEAST_RED) / 100.0);
  gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
  set_class(bar, "low", l->left <= NEARLY_USED_UP);
  g_autofree char *spoken = g_strdup_printf("%s, %s", name, left);
  accessible_name(bar, spoken);
  gtk_label_set_xalign(GTK_LABEL(time), 1);
  gtk_size_group_add_widget(times, time);
  style(line, "line");
  add(line, bar, 1);
  add(line, time, 0);
  add(limit, line, 0);
}
static void fill_provider(Provider *p, GtkSizeGroup *times) {
  Widget *section = box(GTK_ORIENTATION_VERTICAL, 0), *heading = box(GTK_ORIENTATION_HORIZONTAL, 8);
  add(usage_list, section, 0);
  style(heading, "line");
  add(heading, gtk_image_new_from_icon_name(p->logo, GTK_ICON_SIZE_BUTTON), 0);
  add(heading, label(p->name, "title"), 0);
  add(section, heading, 0);
  const char *note = !p->connected ? p->connection : !*p->usage ? "Loading…" : p->reason;
  if (p->connected && !strcmp(p->usage, "ready") && !p->limits->len && !*p->credits && !*p->reason)
    note = "No limits reported for this account.";
  if (*note)
    add(section, wrapped(note, "note", 40), 0);
  for (guint i = 0; p->connected && i < p->limits->len; i++)
    add_limit(section, g_ptr_array_index(p->limits, i), times);
  if (p->connected && *p->credits)
    sheet_line(section, "Credits", p->credits, FALSE);
}
static void fill_usage(void) {
  clear(usage_list);
  g_autoptr(GtkSizeGroup) times = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
  for (guint i = 0; i < G_N_ELEMENTS(providers); i++)
    if (providers[i].installed)
      fill_provider(&providers[i], times);
  gtk_widget_show_all(usage_list);
  fit_height(usage_list, sheet_width() - 16, usage_height());
}
static void ask_usage(void) {
  if ((providers[0].connected || providers[1].connected) && !usage_asked)
    usage_asked = submit("usage", 0, "", NULL, NULL);
}
static gboolean refresh_usage(gpointer unused) {
  usage_asked = FALSE;
  ask_usage();
  return G_SOURCE_CONTINUE;
}
static void show_usage(Widget *w, void *unused) {
  if (!ready)
    return;
  Sheet *sheet = new_sheet("Usage", NULL, "Done");
  add(sheet->body, wrapped("Usage", "heading", 40), 0);
  usage_list = box(GTK_ORIENTATION_VERTICAL, 16);
  add(sheet->body, detail_scroll("Usage", usage_list, usage_height()), 0);
  fill_usage();
  refresh_usage(NULL);
  guint timer = g_timeout_add_seconds(60, refresh_usage, NULL);
  run_sheet(sheet, sheet->ok);
  g_source_remove(timer);
  usage_list = NULL;
  free_sheet(sheet);
}
/* Reaching Claude again leaves its work alone. Codex runs all of its work in one process. */
static void reconnect(const char *name) {
  if (!strcmp(name, "Claude")) {
    submit("reconnect", 0, name, NULL, NULL);
    return;
  }
  gboolean ok = !stops_work || confirm(
      "Stop all active work and reconnect?",
      "Check what each bot last did before you retry.", "Stop and reconnect");
  if (ok && reconnect_available)
    submit("reconnect", 0, name, NULL, NULL);
}
typedef struct {
  Sheet *sheet;
  char *model;
  guint provider, mode;
  gboolean editable;
  Portrait portrait;
  guint owner;
  Widget *new_name;
} Settings;
static Model *find_model(guint from, const char *id) {
  for (guint i = 0; i < models->len; i++) {
    Model *m = g_ptr_array_index(models, i);
    if (m->provider == from && !strcmp(m->id, id))
      return m;
  }
  return NULL;
}
static gboolean execution_changed(Settings *s) {
  return !pending_settings && find_model(s->provider, s->model) &&
         (strcmp(model, s->model) || provider != s->provider || mode != s->mode);
}
static void settings_changed(Settings *s) {
  if (s->new_name) {
    gtk_widget_set_sensitive(s->sheet->ok, has_text(gtk_entry_get_text(GTK_ENTRY(s->new_name))));
    return;
  }
  gtk_widget_set_sensitive(s->sheet->ok, execution_changed(s) ||
                                             s->portrait.look != look_of(s->owner));
}
static void pick_mode(GtkToggleButton *w, Settings *s) {
  if (!gtk_toggle_button_get_active(w))
    return;
  s->mode = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "mode"));
  settings_changed(s);
}
/* A full-width button: a name, then its value. The one in use has a check mark. */
static Widget *option(Sheet *sheet, Widget *group, const char *name, const char *value,
                      gboolean chosen, int response) {
  Widget *w = sheet_button(sheet, group, "", "option", response);
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *text = label(name, "label"), *detail = label(value, "muted");
  gtk_label_set_xalign(GTK_LABEL(text), 0);
  gtk_label_set_ellipsize(GTK_LABEL(text), PANGO_ELLIPSIZE_END);
  gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign(GTK_LABEL(detail), 1);
  gtk_container_remove(GTK_CONTAINER(w), gtk_bin_get_child(GTK_BIN(w)));
  gtk_container_add(GTK_CONTAINER(w), line);
  add(line, text, !*value);
  add(line, detail, *value != '\0');
  if (chosen)
    add(line, gtk_image_new_from_icon_name("bloody-check-symbolic", GTK_ICON_SIZE_BUTTON), 0);
  g_object_set_data(G_OBJECT(w), "value", detail);
  g_autofree char *spoken = g_strdup_printf("%s%s%s%s", name, *value ? ", " : "", value, chosen ? ", in use" : "");
  accessible_name(w, spoken);
  return w;
}
static guint live_schedules(void) {
  guint live = 0;
  for (guint i = 0; i < schedules->len; i++)
    live += !((Schedule *)g_ptr_array_index(schedules, i))->stopped;
  return live;
}
static void show_schedules(void) {
  int picked;
  do {
    Sheet *sheet = new_sheet("Schedules", NULL, "Done");
    Widget *group = box(GTK_ORIENTATION_VERTICAL, 0);
    add(sheet->body, wrapped("Schedules", "heading", 40), 0);
    for (guint i = 0; i < schedules->len; i++) {
      Schedule *s = g_ptr_array_index(schedules, i);
      option(sheet, group, s->title, s->stopped ? "Stopped" : s->paused ? "Paused" : s->next, FALSE, i + 1);
    }
    add(sheet->body, detail_scroll("Schedules", group, 320), 0);
    picked = run_sheet(sheet, sheet->ok);
    free_sheet(sheet);
    if (picked > 0)
      show_schedule(picked);
  } while (picked > 0 && ready);
}
static void free_model(gpointer data) {
  Model *m = data;
  g_free(m->id);
  g_free(m->name);
  g_free(m);
}
static gboolean pick_model(Settings *s) {
  Sheet *sheet = new_sheet("Model", "Cancel", NULL);
  Widget *list = box(GTK_ORIENTATION_VERTICAL, 16), *focus = NULL;
  add(sheet->body, wrapped("Model", "heading", 40), 0);
  /* The list can change while the sheet is open, so keep what it showed. */
  g_autoptr(GPtrArray) shown = g_ptr_array_new_with_free_func(free_model);
  for (guint from = 0; from < G_N_ELEMENTS(providers); from++) {
    if (!providers[from].connected)
      continue;
    Widget *group = box(GTK_ORIENTATION_VERTICAL, 0);
    for (guint i = 0; i < models->len; i++) {
      Model *m = g_ptr_array_index(models, i);
      if (m->provider != from)
        continue;
      Model *copy = g_new0(Model, 1);
      *copy = (Model){from, g_strdup(m->id), g_strdup(m->name)};
      g_ptr_array_add(shown, copy);
      gboolean current_model = from == s->provider && !strcmp(m->id, s->model);
      Widget *w = option(sheet, group, m->name, "", current_model, shown->len);
      if (current_model || !focus)
        focus = w;
    }
    Widget *section = box(GTK_ORIENTATION_VERTICAL, 0);
    sheet_line(section, providers[from].name, "", TRUE);
    add(section, group, 0);
    add(list, section, 0);
  }
  add(sheet->body, detail_scroll("Models", list, 400), 0);
  int picked = run_sheet(sheet, focus);
  if (picked > 0) {
    Model *m = g_ptr_array_index(shown, picked - 1);
    s->provider = m->provider;
    replace(&s->model, m->id, strlen(m->id));
  }
  free_sheet(sheet);
  return picked > 0;
}
static void set_option(Widget *w, const char *name, const char *value) {
  gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(w), "value")), value);
  g_autofree char *spoken = g_strdup_printf("%s, %s", name, value);
  accessible_name(w, spoken);
}
static const char *const permission_modes[] = {"AskMe", "ApproveForMe", "FullAccess"};
static void permission_choices(Settings *s) {
  Widget *access = box(GTK_ORIENTATION_VERTICAL, 0), *first = NULL;
  gtk_widget_set_sensitive(access, s->editable);
  for (guint i = 0; i < G_N_ELEMENTS(permission_modes); i++) {
    Widget *choice = gtk_radio_button_new_with_label_from_widget(
        first ? GTK_RADIO_BUTTON(first) : NULL, permission_names[i]);
    first = first ? first : choice;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(choice), s->mode == i);
    g_object_set_data(G_OBJECT(choice), "mode", GUINT_TO_POINTER(i));
    g_signal_connect(choice, "toggled", G_CALLBACK(pick_mode), s);
    add(access, choice, 1);
  }
  field(s->sheet->body, "Permissions", access);
}
static const char *model_shown(Settings *s) {
  Model *chosen = find_model(s->provider, s->model);
  return chosen ? chosen->name : *s->model ? s->model : "None";
}
static gboolean allow_full_access(void) {
  return confirm("Enable Full access?",
                 "This bot can run commands outside the workspace, without a sandbox.", "Enable");
}
static void add_execution(struct json_object *o, Settings *s) {
  json_object_object_add(o, "model", json_object_new_string(s->model));
  json_object_object_add(o, "provider", json_object_new_string(providers[s->provider].name));
  json_object_object_add(o, "mode", json_object_new_string(permission_modes[s->mode]));
}
static void name_typed(GtkEntry *entry, Settings *s) {
  settings_changed(s);
}
static void new_bot(Widget *w, void *unused) {
  if (!ready)
    return;
  enum { PICK_PORTRAIT = 1, PICK_MODEL };
  enum { APPROVE_FOR_ME = 1, FULL_ACCESS };
  Sheet *sheet = new_sheet("New bot", "Cancel", "Create");
  Widget *name = gtk_entry_new(), *scroll, *role = text_area("Instructions", 72, &scroll);
  Settings s = {.sheet = sheet, .provider = provider, .mode = APPROVE_FOR_ME, .editable = TRUE, .new_name = name};
  s.model = g_strdup(find_model(provider, model) ? model : "");
  Widget *who = box(GTK_ORIENTATION_HORIZONTAL, 12);
  portrait_button(&s.portrait, sheet, who, 48, PICK_PORTRAIT);
  show_portrait(&s.portrait, automatic_look(g_hash_table_size(conversations)));
  gtk_entry_set_max_length(GTK_ENTRY(name), 48);
  accessible_name(name, "Name");
  gtk_box_set_child_packing(GTK_BOX(who), field(who, "Name", name), TRUE, TRUE, 0, GTK_PACK_START);
  add(sheet->body, who, 0);
  field(sheet->body, "Instructions", scroll);
  permission_choices(&s);
  Widget *models_row = option(sheet, sheet->body, "Model", "–", FALSE, PICK_MODEL);
  g_signal_connect(name, "changed", G_CALLBACK(name_typed), &s);
  g_signal_connect(name, "activate", G_CALLBACK(sheet_activated), sheet);
  settings_changed(&s);
  Widget *at = name;
  int response;
  do {
    set_option(models_row, "Model", model_shown(&s));
    gtk_widget_set_sensitive(models_row, models->len > 0);
    response = run_sheet(sheet, at);
    at = response == PICK_PORTRAIT ? s.portrait.button : response == PICK_MODEL ? models_row : sheet->ok;
    if (response == PICK_PORTRAIT)
      pick_portrait(&s.portrait);
    if (response == PICK_MODEL)
      pick_model(&s);
  } while (ready && (response == PICK_PORTRAIT || response == PICK_MODEL ||
                     (response == GTK_RESPONSE_OK && s.mode == FULL_ACCESS && !allow_full_access())));
  if (response == GTK_RESPONSE_OK) {
    g_autofree char *instructions = buffer_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(role)));
    struct json_object *o = request("new", selected, gtk_entry_get_text(GTK_ENTRY(name)));
    json_object_object_add(o, "role", json_object_new_string(instructions));
    json_object_object_add(o, "face", json_object_new_int(s.portrait.look));
    add_execution(o, &s);
    send_request(o);
  }
  free_sheet(sheet);
  g_free(s.model);
}
static void settings(Widget *w, void *data) {
  if (!ready)
    return;
  enum { PICK_MODEL = 1, OPEN_MEMORY, OPEN_SCHEDULES, PICK_PORTRAIT, RECONNECT,
         LAST = RECONNECT + G_N_ELEMENTS(providers) };
  Sheet *sheet = new_sheet("Settings", "Cancel", "Save");
  guint owner = selected;
  Settings s = {.sheet = sheet, .model = g_strdup(model),
                .provider = provider, .mode = mode,
                .editable = models->len && !pending_settings, .owner = owner};
  Widget *who = box(GTK_ORIENTATION_HORIZONTAL, 12);
  Widget *name = label(gtk_label_get_text(GTK_LABEL(panels[0].title)), "heading");
  gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
  portrait_button(&s.portrait, sheet, who, 48, PICK_PORTRAIT);
  show_portrait(&s.portrait, look_of(owner));
  add(who, name, 0);
  add(sheet->body, who, 0);

  permission_choices(&s);

  Widget *group = box(GTK_ORIENTATION_VERTICAL, 0);
  Widget *models_row = option(sheet, group, "Model", "–", FALSE, PICK_MODEL);
  Widget *memory = option(sheet, group, "Memory", "–", FALSE, OPEN_MEMORY);
  Widget *planned = option(sheet, group, "Schedules", "–", FALSE, OPEN_SCHEDULES);
  gtk_widget_set_sensitive(models_row, s.editable);
  add(sheet->body, group, 0);
  for (guint i = 0; i < G_N_ELEMENTS(providers); i++) {
    Provider *p = &providers[i];
    if (!p->installed)
      continue;
    g_autofree char *who = *p->account ? g_strdup_printf("%s · %s", p->name, p->account)
                                       : g_strdup(p->name);
    Widget *renew = option(sheet, group, who, "Reconnect", FALSE, RECONNECT + i);
    gtk_widget_set_sensitive(renew, i || reconnect_available);
    if (!p->connected && *p->connection)
      add(sheet->body, wrapped(p->connection, "note", 40), 0);
  }

  gboolean choosing = s.editable && (w == panels[0].choose || w == panels[1].choose);
  Widget *at = s.portrait.button;
  int response;
  do {
    g_autofree char *count = g_strdup_printf("%u", memories->len);
    set_option(models_row, "Model", model_shown(&s));
    set_option(memory, "Memory", count);
    g_autofree char *plans = g_strdup_printf("%u", live_schedules());
    set_option(planned, "Schedules", plans);
    gtk_widget_set_no_show_all(planned, !schedules->len);
    gtk_widget_set_visible(planned, schedules->len > 0);
    settings_changed(&s);
    response = choosing ? PICK_MODEL : run_sheet(sheet, at);
    at = choosing ? sheet->ok : response == PICK_MODEL ? models_row : response == OPEN_MEMORY ? memory :
         response == OPEN_SCHEDULES ? planned : s.portrait.button;
    if (response == PICK_MODEL && !pick_model(&s) && choosing)
      response = GTK_RESPONSE_CANCEL;
    choosing = FALSE;
    if (response == OPEN_MEMORY)
      show_memory();
    if (response == OPEN_SCHEDULES)
      show_schedules();
    if (response == PICK_PORTRAIT)
      pick_portrait(&s.portrait);
  } while (response >= PICK_MODEL && response < RECONNECT && ready);

  if (response >= RECONNECT && response < LAST)
    reconnect(providers[response - RECONNECT].name);
  if (response == GTK_RESPONSE_OK) {
    gboolean execution = execution_changed(&s), ok = execution;
    if (ok && mode != s.mode && s.mode == 2)
      ok = allow_full_access();
    if (ok && owner_active)
      ok = confirm("Stop this bot’s work and change settings?",
                   "Its threads stop too. Check what they last did before you continue.",
                   "Stop and change");
    else if (ok && has_session)
      ok = confirm("Change settings?",
                   "This bot’s conversations will need a fresh session. Messages stay.",
                   "Change");
    if ((ok || !execution) && s.portrait.look != look_of(owner)) {
      struct json_object *o = request("portrait", owner, "");
      json_object_object_add(o, "face", json_object_new_int(s.portrait.look));
      send_request(o);
    }
    if (ok && !pending_settings) {
      struct json_object *o = request("settings", owner, s.model);
      add_execution(o, &s);
      send_request(o);
    }
  }
  free_sheet(sheet);
  g_free(s.model);
}
static void unblock(Widget *w, Panel *p) {
  if (!ready)
    return;
  if (p->way == RECONNECT_PROVIDER) {
    reconnect(p->provider);
  } else if (p->way == CHOOSE_MODEL) {
    /* A thread another bot works in uses that bot's model. */
    if (p->bot != selected)
      switch_bot(NULL, GUINT_TO_POINTER(p->bot));
    settings(w, NULL);
  }
}
static void recover(Widget *w, Panel *p) {
  const char *title = p->retry ? "Retry your last message in a fresh session?"
                               : "Start a fresh session?";
  const char *detail = p->retry
      ? "First check whether the last attempt already changed anything."
      : "Messages stay.";
  if (confirm(title, detail, p->retry ? "Retry" : "Start") &&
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
static void fit_details(Panel *p) {
  fit_height(p->action, column_width(gtk_widget_get_allocated_width(p->box)) - 24, 240);
}
static gboolean fit_later(gpointer data) {
  Panel *p = data;
  p->align_id = 0;
  fit_details(p);
  fit_entry(p);
  return G_SOURCE_REMOVE;
}
static void pane_resize(Widget *w, GtkAllocation *area, Panel *p) {
  if (area->width == p->width)
    return;
  p->width = area->width;
  if (!p->align_id)
    p->align_id = g_idle_add(fit_later, p);
}
static void carry_messages(Panel *p, int up) {
  if (!up || !p->chat || !p->chat->follows || !desktop_animates())
    return;
  Motion *m = motion(p->list);
  m->at.y = CLAMP(m->at.y + up, -LONGEST_RISE, LONGEST_RISE);
  move_to(p->list, AT_REST, ENTER_MS);
}
static void list_allocated(Widget *w, GtkAllocation *area, Panel *p) {
  int left, top;
  gboolean reflowed = area->width != p->column;
  if (gtk_widget_translate_coordinates(w, window, 0, 0, &left, &top)) {
    if (p->gliding && left != p->left) {
      Motion *m = motion(p->body);
      m->at.x = CLAMP(m->at.x + p->left - left, -LONGEST_SLIDE, LONGEST_SLIDE);
      move_to(p->body, AT_REST, ENTER_MS);
    }
    p->gliding = FALSE;
    p->left = left;
  }
  if (p->list_height && !reflowed)
    carry_messages(p, area->height - p->list_height);
  p->column = area->width;
  p->list_height = area->height;
}
static void dock_allocated(Widget *w, GtkAllocation *area, Panel *p) {
  if (p->dock_height && p->list_height && area->width == p->column)
    carry_messages(p, area->height - p->dock_height);
  p->dock_height = area->height;
}
static void reveal(Panel *p, Widget *w, gboolean on, double rise) {
  gboolean appears = on && !gtk_widget_get_visible(w) && p->list_height && desktop_animates();
  gtk_widget_set_visible(w, on);
  if (appears)
    enter_from(w, (Pose){0, rise, 0}, ENTER_MS);
}
static void build_viewer(void) {
  viewer.box = box(GTK_ORIENTATION_VERTICAL, 0);
  style(viewer.box, "pane");
  Widget *bar = header(viewer.box, 3);
  viewer.title = label("", "title");
  gtk_label_set_ellipsize(GTK_LABEL(viewer.title), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_set_center_widget(GTK_BOX(bar), viewer.title);
  viewer.close = icon_button("bloody-back-symbolic", "Close view", G_CALLBACK(leave_view), NULL);
  add(bar, viewer.close, 0);
  Widget *body = viewer.body = box(GTK_ORIENTATION_VERTICAL, 0);
  style(body, "viewer");
  viewer.text = gtk_text_view_new();
  gtk_text_view_set_editable(GTK_TEXT_VIEW(viewer.text), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(viewer.text), FALSE);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(viewer.text), FALSE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(viewer.text), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(viewer.text), 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(viewer.text), 8);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(viewer.text), 8);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(viewer.text), GTK_WRAP_WORD_CHAR);
  viewer.image = gtk_image_new();
  gtk_widget_set_valign(viewer.image, GTK_ALIGN_START);
  viewer.note = selectable(wrapped("", "muted", 40));
  viewer.scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(viewer.scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(viewer.scroll), viewer.text);
  gtk_widget_set_can_focus(viewer.scroll, FALSE);
  glide_wheel(viewer.scroll);
  ring(viewer.text, viewer.scroll);
  Widget *pictures = scroller("Picture");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pictures), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(pictures), viewer.image);
  add(body, viewer.scroll, 1);
  add(body, pictures, 1);
  add(body, viewer.note, 0);
  build_timeline(body);
  g_object_bind_property(viewer.text, "visible", viewer.scroll, "visible", G_BINDING_SYNC_CREATE);
  g_object_bind_property(viewer.image, "visible", pictures, "visible", G_BINDING_SYNC_CREATE);
  add(viewer.box, body, 1);
}
static void panel(Panel *p, gboolean second) {
  p->bubbles = g_ptr_array_new();
  p->box = box(GTK_ORIENTATION_VERTICAL, 0);
  style(p->box, "pane");

  Widget *bar = header(p->box, 1 + second);
  p->title = label("Bloody", "title");
  gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_END);
  gtk_box_set_center_widget(GTK_BOX(bar), p->title);
  if (second) {
    p->leave = icon_button("bloody-back-symbolic", "Close thread", G_CALLBACK(leave_side), NULL);
    add(bar, p->leave, 0);
    p->share = button("Share result", G_CALLBACK(report), NULL);
    gtk_box_pack_end(GTK_BOX(bar), p->share, FALSE, FALSE, 0);
  } else {
    show_sidebar = icon_button("bloody-sidebar-symbolic", "Show bots", G_CALLBACK(toggle), NULL);
    gtk_widget_set_no_show_all(show_sidebar, TRUE);
    add(bar, show_sidebar, 0);
    gtk_box_pack_end(GTK_BOX(bar),
                     icon_button("bloody-settings-symbolic", "Settings", G_CALLBACK(settings), NULL),
                     FALSE, FALSE, 0);
  }
  p->activity = icon_button("bloody-terminal-symbolic", "Activity", G_CALLBACK(open_activity), p);
  gtk_box_pack_end(GTK_BOX(bar), p->activity, FALSE, FALSE, 0);

  p->scroll = scroller("Messages");
  p->list = box(GTK_ORIENTATION_VERTICAL, 4);
  style(p->list, "messages");
  gtk_widget_set_valign(p->list, GTK_ALIGN_END);
  gtk_container_add(GTK_CONTAINER(p->scroll), centred(p->list));
  g_signal_connect(p->list, "size-allocate", G_CALLBACK(list_allocated), p);
  p->body = box(GTK_ORIENTATION_VERTICAL, 0);
  add(p->box, p->body, 1);
  add(p->body, p->scroll, 1);
  GtkAdjustment *vertical =
      gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll));
  g_signal_connect(vertical, "changed", G_CALLBACK(scroll_bounds), p);
  g_signal_connect(vertical, "value-changed", G_CALLBACK(scroll_position), p);

  p->dock = box(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_bottom(p->dock, 16);
  add(p->body, centred(p->dock), 0);
  g_signal_connect(p->dock, "size-allocate", G_CALLBACK(dock_allocated), p);

  p->status_row = box(GTK_ORIENTATION_HORIZONTAL, 8);
  p->status = selectable(wrapped("", "muted", 60));
  add(p->status_row, p->status, 1);
  add(p->dock, p->status_row, 0);

  p->recover = button("Continue with a fresh session", G_CALLBACK(recover), p);
  p->choose = button("Choose model", G_CALLBACK(unblock), p);
  style(p->recover, "primary");
  style(p->choose, "primary");
  gtk_widget_set_halign(p->recover, GTK_ALIGN_START);
  gtk_widget_set_halign(p->choose, GTK_ALIGN_START);
  add(p->dock, p->recover, 0);
  add(p->dock, p->choose, 0);

  p->approval = box(GTK_ORIENTATION_VERTICAL, 12);
  style(p->approval, "approval");
  accessible_name(p->approval, "Approval requested");
  p->action = selectable(wrapped("", "command", 60));
  add(p->approval, detail_scroll("Requested action", p->action, 240), 0);
  Widget *buttons = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *decline = button("Decline", G_CALLBACK(on_decision), p);
  Widget *allow = button("Allow once", G_CALLBACK(on_decision), p);
  style(allow, "primary");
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
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(p->entry), ENTRY_SIDE);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(p->entry), ENTRY_SIDE);
  g_signal_connect(p->entry, "key-press-event", G_CALLBACK(composer_key), p);
  ring(p->entry, composer);
  p->entry_scroll = detail_scroll("Message", p->entry, TALLEST_ENTRY);
  g_signal_connect_after(p->entry_scroll, "size-allocate", G_CALLBACK(entry_allocated), p);
  g_signal_handlers_disconnect_by_func(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->entry_scroll)),
                                       scroll_stop, p->entry_scroll);
  gtk_widget_set_valign(p->entry_scroll, GTK_ALIGN_CENTER);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(p->entry_scroll), ENTRY_ROW);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(p->entry), ENTRY_ABOVE);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(p->entry), ENTRY_BELOW);
  Widget *overlay = gtk_overlay_new();
  gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
  gtk_container_add(GTK_CONTAINER(overlay), p->entry_scroll);
  p->placeholder = label("Message Bloody", "placeholder");
  gtk_label_set_ellipsize(GTK_LABEL(p->placeholder), PANGO_ELLIPSIZE_END);
  gtk_widget_set_halign(p->placeholder, GTK_ALIGN_START);
  gtk_widget_set_valign(p->placeholder, GTK_ALIGN_CENTER);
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
    chat->index = i;
    chat->draft = gtk_text_buffer_new(NULL);
    chat->follows = TRUE;
    g_signal_connect(chat->draft, "changed", G_CALLBACK(draft_changed), NULL);
    g_signal_connect(chat->draft, "changed", G_CALLBACK(save_draft_soon), chat);
    g_signal_connect(chat->draft, "insert-text", G_CALLBACK(limit_draft), NULL);
    g_hash_table_insert(conversations, key, chat);
  }
  return chat;
}
void window_begin(const char *user, size_t n, uint64_t reserved) {
  ready = TRUE;
  set_notice("");
  if (memory_reserved != reserved)
    memory_changed = TRUE;
  memory_reserved = reserved;
  if (rendered_selected != selected) {
    rendered_selected = selected;
    memory_changed = TRUE;
  }
  bot_count = 0;
  memory_count = 0;
  g_ptr_array_set_size(schedules, 0);
  timeline.filled = 0;
  timeline.now = NULL;
  GHashTableIter it;
  gpointer value;
  g_hash_table_iter_init(&it, conversations);
  while (g_hash_table_iter_next(&it, NULL, &value))
    ((Conversation *)value)->unread_in_sides = 0;
  g_ptr_array_set_size(models, 0);
}
void window_provider(uint64_t which, const char *account, size_t an, const char *status,
                     size_t sn, bool is_connected, bool installed, const char *usage,
                     size_t un, const char *reason, size_t rn, const char *credits, size_t cn) {
  Provider *p = &providers[which];
  replace(&p->account, account, an);
  replace(&p->connection, status, sn);
  replace(&p->usage, usage, un);
  replace(&p->reason, reason, rn);
  replace(&p->credits, credits, cn);
  if (p->connected != is_connected)
    usage_asked = FALSE;
  p->connected = is_connected;
  p->installed = installed;
  g_ptr_array_set_size(p->limits, 0);
}
void window_limit(uint64_t which, const char *name, size_t n, uint64_t left, uint64_t minutes,
                  uint64_t resets_at) {
  Limit *l = g_new0(Limit, 1);
  l->name = g_strndup(name, n);
  l->left = MIN(left, 100);
  l->minutes = MIN(minutes, G_MAXUINT);
  l->resets_at = MIN(resets_at, G_MAXINT64);
  g_ptr_array_add(providers[which].limits, l);
}
void window_providers_end(void) {
  g_autoptr(GString) now = g_string_new(NULL);
  for (guint i = 0; i < G_N_ELEMENTS(providers); i++) {
    Provider *p = &providers[i];
    g_string_append_printf(now, "%d %d\n%s\n%s\n%s\n%s", p->installed, p->connected,
                           p->connection, p->usage, p->reason, p->credits);
    for (guint j = 0; j < p->limits->len; j++) {
      Limit *l = g_ptr_array_index(p->limits, j);
      g_string_append_printf(now, "\n%s %u %u %" G_GINT64_FORMAT, l->name, l->left,
                             l->minutes, l->resets_at);
    }
  }
  static char *shown;
  gboolean changed = g_strcmp0(shown, now->str) != 0;
  replace(&shown, now->str, now->len);
  if (!usage_list)
    return;
  /* Replies stream while this is open. Rebuilding for each would lose the scroll. */
  if (changed)
    fill_usage();
  ask_usage();
}
void window_unsent(uint64_t index, const char *text, size_t n) {
  Conversation *chat = conversation(index);
  gboolean first_seen = !chat->saved;
  replace(&chat->saved, text, n);
  if (first_seen && n)
    gtk_text_buffer_set_text(chat->draft, text, n);
}
void window_observe(uint64_t index, uint64_t parent, uint64_t replies,
                    uint64_t messages, const char *last_sent, size_t length,
                    bool visible) {
  Conversation *chat = conversation(index);
  if (chat->seen && replies > chat->replies)
    chat->unread += replies - chat->replies;
  if (visible)
    chat->unread = 0;
  chat->seen = TRUE;
  chat->replies = replies;
  if (parent)
    conversation(parent - 1)->unread_in_sides += chat->unread;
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
static Row *new_row(Widget *parent, GCallback cb, guint i) {
  Row *row = g_new0(Row, 1);
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  row->button = gtk_button_new();
  style(row->button, "row");
  row->face = imp_new(32);
  add(line, row->face, 0);
  row->name = label("", "label");
  gtk_label_set_xalign(GTK_LABEL(row->name), 0);
  gtk_label_set_ellipsize(GTK_LABEL(row->name), PANGO_ELLIPSIZE_END);
  row->busy = label("…", "muted");
  row->unread = label("", "count");
  gtk_widget_set_valign(row->unread, GTK_ALIGN_CENTER);
  add(line, row->name, 1);
  add(line, row->busy, 0);
  add(line, row->unread, 0);
  gtk_container_add(GTK_CONTAINER(row->button), line);
  g_signal_connect(row->button, "clicked", cb, GUINT_TO_POINTER(i));
  add(parent, row->button, 0);
  gtk_widget_show_all(row->button);
  return row;
}
static void set_count(Widget *w, guint64 count) {
  g_autofree char *text = count > 99 ? g_strdup("99+")
                                     : g_strdup_printf("%" G_GUINT64_FORMAT, count);
  set(w, text, strlen(text));
  gtk_widget_set_visible(w, count > 0);
}
static void set_row(Row *row, const char *name, size_t n, gboolean busy,
                    guint64 unread, gboolean active) {
  g_autofree char *title = g_strndup(name, n);
  set(row->name, title, strlen(title));
  gtk_widget_set_visible(row->busy, busy);
  set_count(row->unread, unread);
  set_class(row->button, "selected", active);
  GString *hint = g_string_new(title);
  if (busy)
    g_string_append(hint, ", working");
  if (unread)
    g_string_append_printf(hint, ", %" G_GUINT64_FORMAT " unread", unread);
  accessible_name(row->button, hint->str);
  gtk_widget_set_tooltip_text(row->button, n > 20 ? title : NULL);
  g_string_free(hint, TRUE);
}
void window_bot(uint64_t i, const char *name, size_t n, uint64_t look, bool busy,
                bool active) {
  guint slot = bot_count++;
  if (slot == bot_rows->len)
    g_ptr_array_add(bot_rows, new_row(bots, G_CALLBACK(switch_bot), i));
  if (i >= bot_ids->len)
    g_ptr_array_set_size(bot_ids, i + 1);
  Row *row = g_ptr_array_index(bot_ids, i) = g_ptr_array_index(bot_rows, slot);
  row->look = look <= G_N_ELEMENTS(portraits) ? look : 0;
  set_look(row->face, look_of(i));
  Conversation *chat = conversation(i);
  set_row(row, name, n, busy,
          chat->unread + (active ? 0 : chat->unread_in_sides), active);
}
void window_model(uint64_t which, const char *id, size_t n, const char *name, size_t nn) {
  Model *m = g_new0(Model, 1);
  *m = (Model){which, g_strndup(id, n), g_strndup(name, nn)};
  g_ptr_array_add(models, m);
}
void window_settings(uint64_t which, const char *name, size_t n, uint64_t value, bool busy,
                     bool needs_session, bool pending) {
  provider = which;
  replace(&model, name, n);
  mode = value;
  if (owner_active != busy || pending_settings != pending)
    memory_changed = TRUE;
  owner_active = busy;
  has_session = needs_session;
  pending_settings = pending;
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
void window_schedule(uint64_t id, const char *title, size_t tn, const char *task, size_t kn,
                     const char *cadence, size_t cn, const char *next, size_t nn, bool paused,
                     bool stopped, bool running) {
  Schedule *s = g_new0(Schedule, 1);
  *s = (Schedule){id, g_strndup(title, tn), g_strndup(task, kn), g_strndup(cadence, cn),
                  g_strndup(next, nn), paused, stopped, running,
                  g_ptr_array_new_with_free_func(g_free)};
  g_ptr_array_add(schedules, s);
}
void window_occurrence(const char *at, size_t n, const char *outcome, size_t on) {
  Schedule *s = g_ptr_array_index(schedules, schedules->len - 1);
  g_ptr_array_add(s->runs, g_strndup(at, n));
  g_ptr_array_add(s->runs, g_strndup(outcome, on));
}
void window_panel(bool second, uint64_t i, const char *name, size_t n,
                  const char *role, size_t r, bool enabled, bool busy,
                  bool stopping, bool can_share, uint64_t back) {
  Panel *p = current = &panels[second];
  if (!p->chat || p->index != i) {
    p->chat = conversation(i);
    p->index = i;
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(p->entry), p->chat->draft);
    p->latest = NULL;
    p->list_height = p->dock_height = 0;
    move_to(p->list, AT_REST, 0);
    stop_glide(p->scroll);
    clear(p->list);
    g_ptr_array_set_size(p->bubbles, 0);
    scroll_bounds(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll)), p);
  }
  p->worked = FALSE;
  p->rendered = 0;
  p->author = 0;
  p->spoke = FALSE;
  p->enabled = enabled;
  p->busy = busy;
  p->stopping = stopping;
  if (p->leave && p->back != back) {
    const char *does = back ? "Back" : "Close thread";
    gtk_widget_set_tooltip_text(p->leave, does);
    accessible_name(p->leave, does);
  }
  p->back = back;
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
  gtk_image_set_from_icon_name(GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(p->send))),
                               busy ? "bloody-stop-symbolic" : "bloody-send-symbolic", GTK_ICON_SIZE_BUTTON);
}
void window_unblock(uint64_t way, uint64_t bot, const char *provider_name, size_t n) {
  current->way = way;
  current->bot = bot;
  replace(&current->provider, provider_name, n);
}
/* Messages and cards share the column. A slot is rebuilt only when its kind changes. */
static Widget *slot(Panel *p, Widget *(*build)(void)) {
  guint at = p->rendered++;
  Widget *w = at < p->bubbles->len ? g_ptr_array_index(p->bubbles, at) : NULL;
  if (w && g_object_get_data(G_OBJECT(w), "build") == build)
    return w;
  if (w)
    gtk_widget_destroy(w);
  w = build();
  g_object_set_data(G_OBJECT(w), "build", build);
  add(p->list, w, 0);
  gtk_box_reorder_child(GTK_BOX(p->list), w, at);
  if (at >= p->bubbles->len && p->list_height && desktop_animates())
    enter_from(w, (Pose){0, 0, 0}, ENTER_MS);
  if (at < p->bubbles->len)
    g_ptr_array_index(p->bubbles, at) = w;
  else
    g_ptr_array_add(p->bubbles, w);
  return w;
}
static void place(Panel *p, Widget *w, gboolean mine, guint author) {
  gboolean turned = p->mine != mine || p->author != author;
  gtk_widget_set_margin_top(w, p->rendered > 1 && turned ? 12 : 0);
  p->spoke = p->spoke && !turned;
  p->mine = mine;
  p->author = author;
}
static Widget *new_bubble(void) {
  Widget *l = label("", "bubble");
  selectable(l);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 64);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_widget_show(l);
  return l;
}
/* Bots talking to each other: the portrait says who wrote it. */
static Widget *new_attributed(void) {
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 8), *face = imp_new(32), *text = new_bubble();
  gtk_widget_set_valign(face, GTK_ALIGN_START);
  add(line, face, 0);
  add(line, text, 0);
  g_object_set_data(G_OBJECT(line), "face", face);
  g_object_set_data(G_OBJECT(line), "text", text);
  gtk_widget_show_all(line);
  return line;
}
static void put_face(Widget *w, guint64 bot) {
  Widget *face = g_object_get_data(G_OBJECT(w), "face");
  gtk_widget_set_visible(face, bot > 0);
  if (bot)
    set_look(face, look_of(bot - 1));
}
static const char *bot_name(guint64 bot) {
  Row *row = bot && bot - 1 < bot_ids->len ? g_ptr_array_index(bot_ids, bot - 1) : NULL;
  return row ? gtk_label_get_text(GTK_LABEL(row->name)) : "";
}
static void open_card(Widget *w, void *unused) {
  switch_side(w, g_object_get_data(G_OBJECT(w), "thread"));
}
static void open_schedule(Widget *w, void *unused) {
  show_schedule(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "schedule")));
}
static Widget *card_with_face(Widget *face) {
  Widget *w = gtk_button_new(), *line = box(GTK_ORIENTATION_HORIZONTAL, 12);
  Widget *text = box(GTK_ORIENTATION_VERTICAL, 4);
  Widget *title = label("", "title"), *detail = label("", "muted");
  Widget *unread = label("", "count");
  Widget *labels[] = {title, detail};
  for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
    gtk_label_set_xalign(GTK_LABEL(labels[i]), 0);
    gtk_label_set_ellipsize(GTK_LABEL(labels[i]), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(labels[i]), 1);
    add(text, labels[i], 0);
  }
  gtk_label_set_single_line_mode(GTK_LABEL(detail), TRUE);
  gtk_widget_set_valign(unread, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
  add(line, face, 0);
  add(line, text, 1);
  add(line, unread, 0);
  gtk_container_add(GTK_CONTAINER(w), line);
  style(w, "thread");
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_widget_set_size_request(w, 320, -1);
  g_object_set_data(G_OBJECT(w), "face", face);
  g_object_set_data(G_OBJECT(w), "title", title);
  g_object_set_data(G_OBJECT(w), "detail", detail);
  g_object_set_data(G_OBJECT(w), "unread", unread);
  g_signal_connect(w, "clicked", G_CALLBACK(open_card), NULL);
  gtk_widget_show_all(w);
  return w;
}
static Widget *new_card(void) {
  return card_with_face(imp_new(32));
}
static void fill_card(Widget *w, const char *title, size_t tn, const char *detail, size_t dn,
                      bool urgent) {
  g_autofree char *line = g_strndup(detail, dn);
  g_strdelimit(line, "\r\n\t", ' ');
  set(g_object_get_data(G_OBJECT(w), "title"), title, tn);
  set(g_object_get_data(G_OBJECT(w), "detail"), line, strlen(line));
  gtk_widget_set_visible(g_object_get_data(G_OBJECT(w), "detail"), *line != '\0');
  set_class(g_object_get_data(G_OBJECT(w), "detail"), "muted", !urgent);
}
static void open_files(Widget *w, void *unused) {
  g_auto(GStrv) paths = g_strsplit(g_object_get_data(G_OBJECT(w), "paths"), "\n", -1);
  guint owner = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "owner"));
  int picked = 1;
  if (g_strv_length(paths) > 1) {
    Sheet *sheet = new_sheet("Files", "Cancel", NULL);
    Widget *group = box(GTK_ORIENTATION_VERTICAL, 0), *first = NULL;
    add(sheet->body, wrapped("Files", "heading", 40), 0);
    for (guint i = 0; paths[i]; i++) {
      g_autofree char *name = g_path_get_basename(paths[i]), *folder = g_path_get_dirname(paths[i]);
      g_autofree char *place = g_path_get_basename(folder);
      Widget *row = option(sheet, group, name, place, FALSE, i + 1);
      first = first ? first : row;
    }
    add(sheet->body, detail_scroll("Files", group, 320), 0);
    picked = run_sheet(sheet, first);
    free_sheet(sheet);
  }
  if (picked > 0 && ready)
    open_view(w, owner, paths[picked - 1]);
}
static Widget *new_files_card(void) {
  Widget *face = gtk_image_new(), *w = card_with_face(face);
  gtk_image_set_from_icon_name(GTK_IMAGE(face), "bloody-file-symbolic", GTK_ICON_SIZE_BUTTON);
  gtk_widget_set_size_request(face, 32, 32);
  gtk_widget_hide(g_object_get_data(G_OBJECT(w), "unread"));
  g_signal_handlers_disconnect_by_func(w, open_card, NULL);
  g_signal_connect(w, "clicked", G_CALLBACK(open_files), NULL);
  return w;
}
void window_files(const char *paths, size_t n, uint64_t count) {
  Panel *p = current;
  Widget *w = slot(p, new_files_card);
  g_autofree char *all = g_strndup(paths, n);
  g_auto(GStrv) each = g_strsplit(all, "\n", -1);
  g_autoptr(GString) names = g_string_new(NULL);
  for (guint i = 0; each[i]; i++) {
    g_autofree char *name = g_path_get_basename(each[i]);
    g_string_append_printf(names, "%s%s", i ? ", " : "", name);
  }
  g_autofree char *title = count > 1 ? g_strdup_printf("%u files", (guint)count) : g_strdup(names->str);
  fill_card(w, title, strlen(title), names->str, count > 1 ? names->len : 0, FALSE);
  g_object_set_data_full(G_OBJECT(w), "paths", g_steal_pointer(&all), g_free);
  g_object_set_data(G_OBJECT(w), "owner", GUINT_TO_POINTER(p->index));
  accessible_name(w, names->str);
  place(p, w, FALSE, 0);
}
void window_work(uint64_t id, const char *title, size_t n, uint64_t at, bool busy) {
  current->worked = TRUE;
  timeline.now = NULL;
  if (!shows_activity())
    return;
  Work *work = NULL;
  while (timeline.filled < timeline.work->len &&
         (work = g_ptr_array_index(timeline.work, timeline.filled))->id != id)
    g_ptr_array_remove_index(timeline.work, timeline.filled);
  if (timeline.filled == timeline.work->len)
    g_ptr_array_add(timeline.work, work = new_work(id));
  timeline.filled++;
  timeline.now = work;
  work->filled = 0;
  work->at = at;
  work->busy = busy;
  set(work->title, title, n);
  g_autofree char *when = busy ? g_strdup("working") : age(at);
  g_autofree char *spoken = g_strdup_printf("%.*s, %s", (int)n, title, when);
  accessible_name(work->button, spoken);
}
void window_step(const char *id, size_t in, uint64_t icon, const char *line, size_t ln, const char *object,
                 size_t on, const char *detail, size_t dn, const char *result, size_t rn, uint64_t at) {
  static const char *const icons[] = {"terminal", "file", "search", "edit", "web", "tool", "note", "decision",
                                      "done", "problem"};
  enum { NOTE = 6, ENDED_WELL = 8, ENDED_BADLY = 9 };
  Work *work = timeline.now;
  if (!work)
    return;
  Step *step = NULL;
  while (work->filled < work->rows->len && !same((step = g_ptr_array_index(work->rows, work->filled))->id, id, in))
    g_ptr_array_remove_index(work->rows, work->filled);
  if (work->filled == work->rows->len)
    g_ptr_array_add(work->rows, step = new_step(work, id, in));
  work->filled++;
  step->at = at;
  g_autofree char *name = g_strdup_printf("bloody-%s-symbolic", icons[MIN(icon, G_N_ELEMENTS(icons) - 1)]);
  gtk_image_set_from_icon_name(GTK_IMAGE(step->icon), name, GTK_ICON_SIZE_BUTTON);
  g_autoptr(GString) shown = g_string_new(NULL), under = g_string_new(NULL);
  add_plain(shown, line, ln);
  if (ln && on)
    g_string_append_c(shown, ' ');
  gsize typed_from = shown->len;
  add_plain(shown, object, on);
  g_strdelimit(shown->str, "\n\t", ' ');
  add_plain(under, detail, dn);
  set(step->label, shown->str, shown->len);
  g_autoptr(PangoAttrList) look = pango_attr_list_new();
  PangoAttribute *typed = pango_attr_family_new("Geist Mono");
  typed->start_index = typed_from;
  pango_attr_list_insert(look, typed);
  gtk_label_set_attributes(GTK_LABEL(step->label), look);
  set_class(step->button, "last", icon >= ENDED_WELL);
  set_class(step->button, "bad", icon == ENDED_BADLY || same("Failed", result, rn) || (rn > 9 && !memcmp(result, "Exit code", 9)));
  set(step->detail, under->str, under->len);
  set_class(step->detail, "command", icon != NOTE);
  set(step->result, result, rn);
  gtk_widget_set_visible(step->result, rn > 0);
  gtk_widget_set_sensitive(step->button, dn > 0);
  if (!dn)
    gtk_widget_hide(step->detail);
  g_autofree char *when = age(at);
  g_autofree char *spoken = g_strdup_printf("%s%s%.*s, %s", shown->str, rn ? ", " : "", (int)rn, result, when);
  accessible_name(step->button, spoken);
}
static Widget *new_schedule_card(void) {
  Widget *face = gtk_image_new(), *w = card_with_face(face);
  gtk_image_set_from_icon_name(GTK_IMAGE(face), "bloody-clock-symbolic", GTK_ICON_SIZE_BUTTON);
  gtk_widget_set_size_request(face, 32, 32);
  gtk_widget_hide(g_object_get_data(G_OBJECT(w), "unread"));
  g_signal_handlers_disconnect_by_func(w, open_card, NULL);
  g_signal_connect(w, "clicked", G_CALLBACK(open_schedule), NULL);
  return w;
}
void window_schedule_card(uint64_t id, const char *title, size_t tn, const char *detail, size_t dn,
                          bool problem) {
  Panel *p = current;
  Widget *w = slot(p, new_schedule_card);
  g_object_set_data(G_OBJECT(w), "schedule", GUINT_TO_POINTER((guint)id));
  fill_card(w, title, tn, detail, dn, problem);
  g_autofree char *spoken = g_strdup_printf("Schedule, %.*s, %.*s", (int)tn, title, (int)dn, detail);
  accessible_name(w, spoken);
  place(p, w, FALSE, 0);
}
void window_card(uint64_t i, uint64_t bot, uint64_t author, const char *title, size_t tn, const char *detail,
                 size_t dn, bool waiting, bool open) {
  Panel *p = current;
  Widget *w = slot(p, new_card);
  g_object_set_data(G_OBJECT(w), "thread", GUINT_TO_POINTER((guint)i));
  put_face(w, bot);
  fill_card(w, title, tn, detail, dn, waiting);
  set_count(g_object_get_data(G_OBJECT(w), "unread"), conversation(i)->unread);
  set_class(w, "selected", open);
  g_autofree char *spoken = g_strdup_printf("%s, %.*s, %.*s", bot ? bot_name(bot) : "Thread",
                                           (int)tn, title, (int)dn, detail);
  accessible_name(w, spoken);
  /* Lines up with the words of the bot that asked. */
  gtk_widget_set_margin_start(w, author ? 40 : 0);
  gtk_widget_set_size_request(w, author ? 280 : 320, -1);
  place(p, w, FALSE, author);
}
void window_message(bool mine, uint64_t bot, const char *s, size_t n) {
  Panel *p = current;
  Widget *row = slot(p, bot ? new_attributed : new_bubble), *l = row;
  if (bot) {
    l = g_object_get_data(G_OBJECT(row), "text");
    put_face(row, bot);
    g_autofree char *spoken = g_strdup_printf("%s: %.*s", bot_name(bot), (int)n, s);
    accessible_name(l, spoken);
  }
  p->latest = l;
  set(l, s, n);
  set_class(l, "mine", mine);
  set_class(l, "theirs", !mine);
  gtk_widget_set_halign(l, mine ? GTK_ALIGN_END : GTK_ALIGN_START);
  gtk_widget_set_margin_start(l, mine ? 48 : 0);
  gtk_widget_set_margin_end(l, mine ? 0 : 48);
  place(p, row, mine, bot);
  /* One portrait for a run of messages. */
  if (bot)
    gtk_widget_set_opacity(g_object_get_data(G_OBJECT(row), "face"), p->spoke ? 0 : 1);
  p->spoke = TRUE;
}
static Widget *new_note(void) {
  Widget *w = selectable(wrapped("", "ended", 64));
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_widget_show(w);
  return w;
}
void window_note(uint64_t bot, const char *s, size_t n) {
  Panel *p = current;
  Widget *w = p->latest = slot(p, new_note);
  set(w, s, n);
  gtk_widget_set_margin_start(w, bot ? 40 : 0);
  place(p, w, FALSE, bot);
}
void window_activity(const char *status, size_t sn, const char *work_state, size_t wn,
                     const char *token, size_t tn, const char *action,
                     size_t an, bool can_answer, bool fresh, bool can_recover, bool retry) {
  Panel *p = current;
  while (p->bubbles->len > p->rendered)
    gtk_widget_destroy(g_ptr_array_remove_index(p->bubbles, p->bubbles->len - 1));
  gtk_widget_set_visible(p->activity, p->worked);
  /* The approval block and a finished reply already say what happened. */
  g_autofree char *text = NULL;
  if (tn || (!sn && same("completed", work_state, wn))) {
    text = g_strdup("");
  } else if (wn && !(sn >= wn && !g_ascii_strncasecmp(status, work_state, wn)) &&
             (!sn || same("failed", work_state, wn) || same("interrupted", work_state, wn))) {
    text = g_strdup_printf("%.*s%s%.*s", (int)wn, work_state, sn ? ". " : "", (int)sn, status);
    text[0] = g_ascii_toupper(text[0]);
  } else {
    text = g_strndup(status, sn);
  }
  set(p->status, text, strlen(text));
  gtk_widget_set_visible(p->status, *text != '\0');
  reveal(p, p->status_row, *text != '\0', 0);
  if (!same(p->token, token, tn)) {
    p->answered = FALSE;
    p->asked_at = g_get_monotonic_time();
  }
  gtk_widget_set_sensitive(p->approval, can_answer && !p->answered);
  replace(&p->token, token, tn);
  set(p->action, action, an);
  reveal(p, p->approval, tn > 0, SHEET_RISE);
  fit_details(p);
  p->retry = retry;
  gtk_widget_set_sensitive(p->recover, can_recover);
  reveal(p, p->recover, fresh, 0);
  gtk_widget_set_sensitive(p->choose, TRUE);
  gtk_button_set_label(GTK_BUTTON(p->choose), p->way == RECONNECT_PROVIDER ? "Reconnect" : "Choose model");
  reveal(p, p->choose, p->way != CLEAR, 0);
}
void window_end(bool second_visible, bool can_reconnect, bool would_stop) {
  while (memories->len > memory_count) {
    g_ptr_array_remove_index(memories, memories->len - 1);
    memory_changed = TRUE;
  }
  if (memory_list && memory_changed)
    fill_memory();
  memory_changed = FALSE;
  if (schedules_changed)
    schedules_changed();
  reconnect_available = can_reconnect;
  stops_work = would_stop;
  has_side = second_visible;
  if (viewer.kind == PREVIEW)
    load_preview();
  else if (viewer.kind == ACTIVITY)
    finish_timeline();
  update_layout();
}
/* Sheets belong to the conversation they were opened from, so they go first. */
static gboolean open_wanted(gpointer data) {
  guint *wanted = data;
  for (GList *l = sheets; l; l = l->next)
    respond(l->data, GTK_RESPONSE_CANCEL);
  if (sheets)
    return G_SOURCE_CONTINUE;
  selected = wanted[0];
  switch_side(NULL, GUINT_TO_POINTER(wanted[1]));
  return G_SOURCE_REMOVE;
}
/* The service passes on a click on a notification. */
static gboolean open_request(const char *line, size_t n) {
  if (n < 8 || memcmp(line, "{\"open\":", 8))
    return FALSE;
  g_autofree char *text = g_strndup(line, n);
  struct json_object *o = json_tokener_parse(text);
  if (!o)
    return TRUE;
  guint *wanted = g_new(guint, 2);
  wanted[0] = json_object_get_int(json_object_object_get(o, "open"));
  wanted[1] = json_object_get_int(json_object_object_get(o, "side"));
  g_autofree char *token =
      g_uri_unescape_string(json_object_get_string(json_object_object_get(o, "token")), NULL);
  if (token && *token)
    gtk_window_set_startup_id(GTK_WINDOW(window), token);
  gtk_window_present(GTK_WINDOW(window));
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, open_wanted, wanted, g_free);
  json_object_put(o);
  return TRUE;
}
/* The service stays quiet while the user is looking, and clears what they have seen. */
static void report_focus(void) {
  static guint told = G_MAXUINT;
  guint shown = has_side ? side : selected;
  guint now = gtk_window_is_active(GTK_WINDOW(window)) ? shown + 1 : 0;
  if (!ready || now == told)
    return;
  if (submit("focus", shown, now ? "active" : "", NULL, NULL))
    told = now;
}
static gboolean appear(gpointer waited);
static gint64 drawn_at;
static guint draw_id;
static gboolean draw_state(gpointer unused) {
  draw_id = 0;
  drawn_at = g_get_monotonic_time();
  redraw();
  appear(NULL);
  report_focus();
  return G_SOURCE_REMOVE;
}
static void draw_soon(void) {
  static const int GAP_MS = 32;
  gint64 since = (g_get_monotonic_time() - drawn_at) / 1000;
  if (since >= GAP_MS && !draw_id)
    draw_state(NULL);
  else if (!draw_id)
    draw_id = g_timeout_add(GAP_MS - since, draw_state, NULL);
}
static gboolean read_state(int from, GIOCondition condition, gpointer unused) {
  char buf[65536];
  ssize_t n;
  while ((n = recv(fd, buf, sizeof buf, MSG_DONTWAIT)) > 0)
    g_string_append_len(incoming, buf, n);
  gboolean disconnected = n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
  char *e;
  gboolean changed = FALSE;
  while ((e = memchr(incoming->str, '\n', incoming->len))) {
    size_t len = e - incoming->str;
    if (!open_request(incoming->str, len) &&
        (!state || strlen(state) != len || memcmp(state, incoming->str, len))) {
      replace(&state, incoming->str, len);
      changed = TRUE;
    }
    g_string_erase(incoming, 0, len + 1);
  }
  if (changed)
    draw_soon();
  if (disconnected) {
    if (draw_id) {
      g_source_remove(draw_id);
      draw_state(NULL);
    }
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
/* The icon takes the place a portrait has in the rows above, so every name in the sidebar lines up. */
static void sidebar_row(Widget *w, const char *icon, const char *text) {
  Widget *line = box(GTK_ORIENTATION_HORIZONTAL, 8);
  Widget *image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
  gtk_widget_set_size_request(image, 32, 24);
  add(line, image, 0);
  add(line, label(text, "label"), 0);
  gtk_container_add(GTK_CONTAINER(w), line);
  style(w, "row");
}
static void sidebar_link(Widget *parent, const char *icon, const char *text, GCallback cb) {
  Widget *w = gtk_button_new();
  sidebar_row(w, icon, text);
  accessible_name(w, text);
  g_signal_connect(w, "clicked", cb, NULL);
  add(parent, w, 0);
}
static enum { SYSTEM, LIGHT, DARK } appearance;
static const char *const appearances[] = {"system", "light", "dark"};
/* What the desktop asks for: 1 is dark, 2 is light, 0 leaves it to the theme. */
static guint desktop_scheme;
static gboolean scheme_known;
static gboolean desktop_is_dark(void) {
  GdkRGBA text;
  if (desktop_scheme)
    return desktop_scheme == 1;
  return gtk_style_context_lookup_color(gtk_widget_get_style_context(window),
                                        "theme_text_color", &text) &&
         text.red + text.green + text.blue > 1.5;
}
static void load_style(void) {
  static GtkCssProvider *css;
  static gboolean shown_dark;
  gboolean dark = appearance == DARK || (appearance == SYSTEM && desktop_is_dark());
  if (css && dark == shown_dark)
    return;
  shown_dark = dark;
  if (css && stage)
    leave_ghost(stage, 1, 0, 0, desktop_animates() ? ENTER_MS : 0, TRUE);
  g_autoptr(GBytes) sheet =
      g_resources_lookup_data("/bloody/style.css", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  if (css) {
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(),
                                                 GTK_STYLE_PROVIDER(css));
    g_object_unref(css);
  }
  css = gtk_css_provider_new();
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
static void take_scheme(GVariant *value) {
  while (g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT)) {
    g_autoptr(GVariant) outer = value;
    value = g_variant_get_variant(outer);
  }
  if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
    desktop_scheme = MIN(g_variant_get_uint32(value), 2);
  g_variant_unref(value);
  load_style();
}
static void scheme_read(GObject *bus, GAsyncResult *result, gpointer unused) {
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, NULL);
  scheme_known = TRUE;
  if (reply)
    take_scheme(g_variant_get_child_value(reply, 0));
  appear(NULL);
}
static void scheme_changed(GDBusConnection *bus, const char *sender, const char *path,
                           const char *interface, const char *signal, GVariant *args, gpointer unused) {
  const char *space, *key;
  GVariant *value;
  if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(ssv)")))
    return;
  g_variant_get(args, "(&s&s@v)", &space, &key, &value);
  if (!strcmp(space, "org.freedesktop.appearance") && !strcmp(key, "color-scheme"))
    take_scheme(value);
  else
    g_variant_unref(value);
}
static void follow_desktop(void) {
  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus) {
    scheme_known = TRUE;
    return;
  }
  static const char *const name = "org.freedesktop.portal.Desktop",
                    *const path = "/org/freedesktop/portal/desktop",
                    *const interface = "org.freedesktop.portal.Settings";
  g_dbus_connection_signal_subscribe(bus, name, interface, "SettingChanged", path, NULL,
                                     G_DBUS_SIGNAL_FLAGS_NONE, scheme_changed, NULL, NULL);
  g_dbus_connection_call(bus, name, path, interface, "Read",
                         g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
                         NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, scheme_read, NULL);
}
/* Window preferences belong to this computer, so they stay out of the workspace. */
static char *preferences_path(void) {
  return g_build_filename(g_get_user_config_dir(), "bloody", "window.ini", NULL);
}
static void load_preferences(void) {
  g_autofree char *path = preferences_path();
  preferences = g_key_file_new();
  g_key_file_load_from_file(preferences, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  g_autofree char *chosen = g_key_file_get_string(preferences, "window", "appearance", NULL);
  for (guint i = 0; chosen && i < G_N_ELEMENTS(appearances); i++)
    if (!strcmp(chosen, appearances[i]))
      appearance = i;
  chosen_pane = MAX(0, g_key_file_get_integer(preferences, "window", "pane", NULL));
}
static void save_preferences(void) {
  g_autofree char *path = preferences_path(), *folder = g_path_get_dirname(path);
  g_mkdir_with_parents(folder, 0700);
  g_key_file_save_to_file(preferences, path, NULL);
}
static void pick_appearance(GtkCheckMenuItem *w, void *choice) {
  if (!gtk_check_menu_item_get_active(w))
    return;
  appearance = GPOINTER_TO_UINT(choice);
  g_key_file_set_string(preferences, "window", "appearance", appearances[appearance]);
  save_preferences();
  load_style();
}
static void fit_menu(Widget *w, GtkAllocation *row, Widget *menu) {
  gtk_widget_set_size_request(menu, row->width, -1);
}
/* Opens on the choice in use, as it does for a pointer. */
static gboolean select_choice(gpointer menu) {
  g_autoptr(GList) items = gtk_container_get_children(GTK_CONTAINER(menu));
  for (GList *l = items; l; l = l->next)
    if (gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(l->data)))
      gtk_menu_shell_select_item(GTK_MENU_SHELL(menu), l->data);
  return G_SOURCE_REMOVE;
}
static void show_choice(Widget *menu, gpointer unused) {
  if (gdk_screen_is_composited(gtk_widget_get_screen(menu)))
    enter_from(menu, (Pose){0, 0, 0}, lively() ? EXIT_MS : 0);
  g_idle_add(select_choice, menu);
}
static void appearance_menu(Widget *parent) {
  static const struct { guint value; const char *name; } choices[] = {
      {LIGHT, "Light"}, {DARK, "Dark"}, {SYSTEM, "System"}};
  Widget *w = gtk_menu_button_new(), *menu = gtk_menu_new(), *first = NULL;
  gtk_container_remove(GTK_CONTAINER(w), gtk_bin_get_child(GTK_BIN(w)));
  sidebar_row(w, "bloody-appearance-symbolic", "Appearance");
  accessible_name(w, "Appearance");
  gtk_menu_button_set_direction(GTK_MENU_BUTTON(w), GTK_ARROW_UP);
  for (guint i = 0; i < G_N_ELEMENTS(choices); i++) {
    Widget *item = gtk_radio_menu_item_new_with_label_from_widget(
        first ? GTK_RADIO_MENU_ITEM(first) : NULL, choices[i].name);
    first = first ? first : item;
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    if (choices[i].value == appearance)
      gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), TRUE);
  }
  g_autoptr(GList) items = gtk_container_get_children(GTK_CONTAINER(menu));
  guint at = 0;
  for (GList *l = items; l; l = l->next)
    g_signal_connect(l->data, "toggled", G_CALLBACK(pick_appearance), GUINT_TO_POINTER(choices[at++].value));
  gtk_widget_show_all(menu);
  gtk_menu_button_set_popup(GTK_MENU_BUTTON(w), menu);
  g_object_set(menu, "rect-anchor-dy", -4, NULL);
  g_signal_connect(w, "size-allocate", G_CALLBACK(fit_menu), menu);
  g_signal_connect(menu, "map", G_CALLBACK(show_choice), NULL);
  add(parent, w, 0);
}
/* Geist ships with the window, so it looks the same whatever fonts are installed.
   GTK already loads fontconfig, so look the call up instead of linking it again. */
static void load_fonts(void) {
  int (*add_font)(void *, const unsigned char *) = NULL;
  *(void **)&add_font = dlsym(RTLD_DEFAULT, "FcConfigAppFontAddFile");
  g_autofree char *folder = g_build_filename(g_get_user_cache_dir(), "bloody", NULL);
  static const char *const names[] = {"Geist-Regular.ttf", "Geist-SemiBold.ttf",
                                      "GeistMono-Regular.ttf"};
  g_mkdir_with_parents(folder, 0700);
  for (guint i = 0; add_font && i < G_N_ELEMENTS(names); i++) {
    g_autofree char *path = g_build_filename(folder, names[i], NULL);
    g_autofree char *source = g_strconcat("/bloody/fonts/", names[i], NULL);
    g_autoptr(GBytes) font = g_resources_lookup_data(source, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    GStatBuf there;
    if (font && (g_stat(path, &there) || (gsize)there.st_size != g_bytes_get_size(font)))
      g_file_set_contents(path, g_bytes_get_data(font, NULL), g_bytes_get_size(font), NULL);
    add_font(NULL, (const unsigned char *)path);
  }
}
/* The window appears once it has something to show, not as an empty frame. */
static gboolean appear(gpointer waited) {
  if (gtk_widget_get_visible(window) || (!waited && (!ready || !scheme_known)))
    return G_SOURCE_REMOVE;
  if (!ready)
    set_notice(fd >= 0 ? "Connecting to the local service…" :
                         "Could not reach the local service. Reopen Bloody to reconnect.");
  gtk_window_present(GTK_WINDOW(window));
  update_layout();
  gtk_widget_grab_focus(panels[side != 0].entry);
  return G_SOURCE_REMOVE;
}
/* Opening Bloody again brings the open window forward. */
static void raise_window(GApplication *app, gpointer unused) {
  if (window && gtk_widget_get_visible(window))
    gtk_window_present(GTK_WINDOW(window));
}
static void remember_size(void) {
  gboolean large = gtk_window_is_maximized(GTK_WINDOW(window));
  int width, height;
  gtk_window_get_size(GTK_WINDOW(window), &width, &height);
  if (!large) {
    g_key_file_set_integer(preferences, "window", "width", width);
    g_key_file_set_integer(preferences, "window", "height", height);
  }
  g_key_file_set_boolean(preferences, "window", "maximized", large);
  save_preferences();
}
/* GTK 3 CSS cannot tell keyboard focus from a click, so mark the window. */
static void track_input(GdkEvent *event, gpointer unused) {
  GtkStyleContext *context = gtk_widget_get_style_context(window);
  Widget *focus = gtk_window_get_focus(GTK_WINDOW(window));
  if (event->type == GDK_BUTTON_PRESS || event->type == GDK_TOUCH_BEGIN)
    pointer_led = TRUE;
  else if (event->type == GDK_KEY_PRESS)
    pointer_led = FALSE;
  if (event->type == GDK_BUTTON_PRESS || event->type == GDK_TOUCH_BEGIN)
    gtk_style_context_remove_class(context, "keys");
  else if (event->type == GDK_KEY_PRESS && !event->key.is_modifier &&
           (event->key.keyval == GDK_KEY_Tab || event->key.keyval == GDK_KEY_ISO_Left_Tab ||
            !(focus && (GTK_IS_TEXT_VIEW(focus) || GTK_IS_ENTRY(focus)))))
    gtk_style_context_add_class(context, "keys");
  gtk_main_do_event(event);
}
static guint held_key;
static gboolean press_button_now(Widget *w, GdkEventKey *key, gpointer unused) {
  Widget *focus = gtk_window_get_focus(GTK_WINDOW(window));
  gboolean presses = key->keyval == GDK_KEY_Return || key->keyval == GDK_KEY_KP_Enter ||
                     key->keyval == GDK_KEY_space || key->keyval == GDK_KEY_KP_Space;
  if (!presses || !GTK_IS_BUTTON(focus) || (key->state & gtk_accelerator_get_default_mod_mask()))
    return FALSE;
  if (held_key != key->keyval) {
    held_key = key->keyval;
    gtk_button_clicked(GTK_BUTTON(focus));
  }
  return TRUE;
}
static gboolean let_go(Widget *w, GdkEvent *event, gpointer unused) {
  held_key = 0;
  return FALSE;
}
int main(int argc, char **argv) {
  signal(SIGPIPE, SIG_IGN);
  load_fonts();
  gtk_init(&argc, &argv);
  g_autoptr(GApplication) app = g_application_new("io.github.metaloozee.bloody", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(raise_window), NULL);
  if (g_application_register(app, NULL, NULL) && g_application_get_is_remote(app)) {
    g_application_activate(app);
    g_dbus_connection_flush_sync(g_application_get_dbus_connection(app), NULL, NULL);
    gdk_notify_startup_complete();
    return 0;
  }
  load_preferences();
  if (argc == 4 && !strcmp(argv[1], "--open")) {
    selected = strtoul(argv[2], NULL, 10);
    side = strtoul(argv[3], NULL, 10);
  }
  fd = connect_service();
  conversations = g_hash_table_new(g_direct_hash, g_direct_equal);
  models = g_ptr_array_new_with_free_func(free_model);
  for (guint i = 0; i < G_N_ELEMENTS(providers); i++) {
    Provider *p = &providers[i];
    p->limits = g_ptr_array_new_with_free_func(free_limit);
    p->account = g_strdup("");
    p->connection = g_strdup("");
    p->usage = g_strdup("");
    p->reason = g_strdup("");
    p->credits = g_strdup("");
  }
  bot_rows = g_ptr_array_new_with_free_func(g_free);
  bot_ids = g_ptr_array_new();
  memories = g_ptr_array_new_with_free_func(free_memory);
  schedules = g_ptr_array_new_with_free_func(free_schedule);
  model = g_strdup("");
  incoming = g_string_new(NULL);
  show_hand_over_controls();
  window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_icon_theme_add_resource_path(gtk_icon_theme_get_default(), "/bloody/icons");
  load_style();
  follow_desktop();
  GtkSettings *desktop = gtk_settings_get_default();
  /* Otherwise every message that had focus stays highlighted. */
  g_object_set(desktop, "gtk-label-select-on-focus", FALSE, NULL);
  g_signal_connect(desktop, "notify::gtk-theme-name", G_CALLBACK(load_style), NULL);
  g_signal_connect(desktop, "notify::gtk-application-prefer-dark-theme",
                   G_CALLBACK(load_style), NULL);
  gdk_event_handler_set(track_input, NULL, NULL);
  gtk_window_set_title(GTK_WINDOW(window), "Bloody");
  gtk_window_set_default_icon_name("bloody");
  int width = g_key_file_get_integer(preferences, "window", "width", NULL);
  int height = g_key_file_get_integer(preferences, "window", "height", NULL);
  gtk_window_set_default_size(GTK_WINDOW(window), width > 0 ? width : 1080, height > 0 ? height : 740);
  if (g_key_file_get_boolean(preferences, "window", "maximized", NULL))
    gtk_window_maximize(GTK_WINDOW(window));
  /* An empty title bar makes GTK draw the frame and leaves the headers to do the rest. */
  Widget *none = box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_window_set_titlebar(GTK_WINDOW(window), none);
  gtk_widget_set_no_show_all(none, TRUE);
  gtk_widget_hide(none);
  g_signal_connect(window, "window-state-event", G_CALLBACK(window_state), NULL);
  g_signal_connect(desktop, "notify::gtk-decoration-layout", G_CALLBACK(fill_controls), NULL);
  g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
  g_signal_connect(window, "delete-event", G_CALLBACK(closing), NULL);
  g_signal_connect(window, "key-press-event", G_CALLBACK(press_button_now), NULL);
  g_signal_connect(window, "key-release-event", G_CALLBACK(let_go), NULL);
  g_signal_connect(window, "focus-out-event", G_CALLBACK(let_go), NULL);
  g_signal_connect(window, "notify::is-active", G_CALLBACK(report_focus), NULL);
  g_signal_connect(window, "key-press-event", G_CALLBACK(sheet_key), NULL);
  g_signal_connect_after(window, "set-focus", G_CALLBACK(focus_moved), NULL);
  g_signal_connect(window, "size-allocate", G_CALLBACK(window_resize), NULL);
  Widget *body = box(GTK_ORIENTATION_VERTICAL, 0);
  stage = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(stage), body);
  gtk_container_add(GTK_CONTAINER(window), stage);
  service_notice = wrapped("", "notice", 95);
  selectable(service_notice);
  gtk_widget_set_no_show_all(service_notice, TRUE);
  Widget *root = box(GTK_ORIENTATION_HORIZONTAL, 0);
  add(body, root, 1);
  add(body, service_notice, 0);
  sidebar = box(GTK_ORIENTATION_VERTICAL, 0);
  style(sidebar, "sidebar");
  gtk_widget_set_size_request(sidebar, 240, -1);
  gtk_box_pack_start(GTK_BOX(root), sidebar, FALSE, TRUE, 0);
  hide_sidebar = icon_button("bloody-sidebar-symbolic", "Hide bots", G_CALLBACK(toggle), NULL);
  add(header(sidebar, 0), hide_sidebar, 0);
  Widget *list = roster = box(GTK_ORIENTATION_VERTICAL, 8);
  style(list, "bots");
  add(sidebar, list, 1);
  bots = box(GTK_ORIENTATION_VERTICAL, 4);
  Widget *sc = scroller("Bots");
  gtk_container_add(GTK_CONTAINER(sc), bots);
  add(list, sc, 1);
  Widget *links = box(GTK_ORIENTATION_VERTICAL, 4);
  sidebar_link(links, "bloody-add-symbolic", "New bot", G_CALLBACK(new_bot));
  sidebar_link(links, "bloody-usage-symbolic", "Usage", G_CALLBACK(show_usage));
  appearance_menu(links);
  add(list, links, 0);
  views = g_object_new(split_get_type(), NULL);
  divider = new_divider();
  build_viewer();
  add(root, views, 1);
  for (int i = 0; i < 2; i++) {
    panel(&panels[i], i);
    gtk_container_add(GTK_CONTAINER(views), panels[i].box);
    if (!i)
      gtk_container_add(GTK_CONTAINER(views), divider);
  }
  gtk_container_add(GTK_CONTAINER(views), viewer.box);
  fill_controls();
  shade = box(GTK_ORIENTATION_VERTICAL, 0);
  style(shade, "shade");
  motion(shade)->done = shade_gone;
  gtk_widget_set_no_show_all(shade, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(stage), shade);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(stage), shade, TRUE);
  gtk_widget_show_all(stage);
  for (guint i = 0; i < G_N_ELEMENTS(panels); i++) {
    Panel *p = &panels[i];
    Widget *hidden[] = {p->activity, p->status_row, p->approval, p->recover, p->choose};
    for (guint j = 0; j < G_N_ELEMENTS(hidden); j++)
      gtk_widget_hide(hidden[j]);
    update_composer(p);
  }
  if (fd >= 0)
    g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, read_state, NULL);
  g_timeout_add(fd >= 0 ? 1500 : 0, appear, GINT_TO_POINTER(1));
  gtk_main();
  return 0;
}
