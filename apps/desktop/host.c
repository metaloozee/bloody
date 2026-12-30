#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <gio/gio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <webgpu/wgpu.h>
#include <wayland-cursor.h>

typedef struct {
  const unsigned char *bytes;
  size_t size;
} Asset;
#define ASSET(name) {name, sizeof name}

static const unsigned char icon_add[] = {
#embed "icons/bloody-add-symbolic.svg"
};
static const unsigned char icon_appearance[] = {
#embed "icons/bloody-appearance-symbolic.svg"
};
static const unsigned char icon_back[] = {
#embed "icons/bloody-back-symbolic.svg"
};
static const unsigned char icon_caret[] = {
#embed "icons/bloody-caret-symbolic.svg"
};
static const unsigned char icon_check[] = {
#embed "icons/bloody-check-symbolic.svg"
};
static const unsigned char icon_claude[] = {
#embed "icons/bloody-claude-symbolic.svg"
};
static const unsigned char icon_clock[] = {
#embed "icons/bloody-clock-symbolic.svg"
};
static const unsigned char icon_close[] = {
#embed "icons/bloody-close-symbolic.svg"
};
static const unsigned char icon_codex[] = {
#embed "icons/bloody-codex-symbolic.svg"
};
static const unsigned char icon_decision[] = {
#embed "icons/bloody-decision-symbolic.svg"
};
static const unsigned char icon_done[] = {
#embed "icons/bloody-done-symbolic.svg"
};
static const unsigned char icon_down[] = {
#embed "icons/bloody-down-symbolic.svg"
};
static const unsigned char icon_edit[] = {
#embed "icons/bloody-edit-symbolic.svg"
};
static const unsigned char icon_file[] = {
#embed "icons/bloody-file-symbolic.svg"
};
static const unsigned char icon_maximize[] = {
#embed "icons/bloody-maximize-symbolic.svg"
};
static const unsigned char icon_minimize[] = {
#embed "icons/bloody-minimize-symbolic.svg"
};
static const unsigned char icon_note[] = {
#embed "icons/bloody-note-symbolic.svg"
};
static const unsigned char icon_problem[] = {
#embed "icons/bloody-problem-symbolic.svg"
};
static const unsigned char icon_restore[] = {
#embed "icons/bloody-restore-symbolic.svg"
};
static const unsigned char icon_search[] = {
#embed "icons/bloody-search-symbolic.svg"
};
static const unsigned char icon_send[] = {
#embed "icons/bloody-send-symbolic.svg"
};
static const unsigned char icon_settings[] = {
#embed "icons/bloody-settings-symbolic.svg"
};
static const unsigned char icon_sidebar[] = {
#embed "icons/bloody-sidebar-symbolic.svg"
};
static const unsigned char icon_stop[] = {
#embed "icons/bloody-stop-symbolic.svg"
};
static const unsigned char icon_terminal[] = {
#embed "icons/bloody-terminal-symbolic.svg"
};
static const unsigned char icon_tool[] = {
#embed "icons/bloody-tool-symbolic.svg"
};
static const unsigned char icon_usage[] = {
#embed "icons/bloody-usage-symbolic.svg"
};
static const unsigned char icon_web[] = {
#embed "icons/bloody-web-symbolic.svg"
};
static const unsigned char geist[] = {
#embed "fonts/Geist-Regular.ttf"
};
static const unsigned char geist_semibold[] = {
#embed "fonts/Geist-SemiBold.ttf"
};
static const unsigned char geist_mono[] = {
#embed "fonts/GeistMono-Regular.ttf"
};
static const Asset icons[] = {
    ASSET(icon_add),
    ASSET(icon_appearance),
    ASSET(icon_back),
    ASSET(icon_caret),
    ASSET(icon_check),
    ASSET(icon_claude),
    ASSET(icon_clock),
    ASSET(icon_close),
    ASSET(icon_codex),
    ASSET(icon_decision),
    ASSET(icon_done),
    ASSET(icon_down),
    ASSET(icon_edit),
    ASSET(icon_file),
    ASSET(icon_maximize),
    ASSET(icon_minimize),
    ASSET(icon_note),
    ASSET(icon_problem),
    ASSET(icon_restore),
    ASSET(icon_search),
    ASSET(icon_send),
    ASSET(icon_settings),
    ASSET(icon_sidebar),
    ASSET(icon_stop),
    ASSET(icon_terminal),
    ASSET(icon_tool),
    ASSET(icon_usage),
    ASSET(icon_web),
};
static const Asset fonts[] = {ASSET(geist), ASSET(geist_semibold), ASSET(geist_mono)};

uint64_t bloody_icon(uint64_t which, unsigned char *out, size_t room) {
  if (which >= G_N_ELEMENTS(icons) || icons[which].size > room)
    return 0;
  memcpy(out, icons[which].bytes, icons[which].size);
  return icons[which].size;
}

int bloody_font(uint64_t which) {
  if (which >= G_N_ELEMENTS(fonts))
    return -1;
  int fd = memfd_create("bloody-font", MFD_CLOEXEC);
  for (size_t written = 0; fd >= 0 && written < fonts[which].size;) {
    ssize_t n = write(fd, fonts[which].bytes + written, fonts[which].size - written);
    if (n <= 0) {
      close(fd);
      return -1;
    }
    written += (size_t)n;
  }
  return fd;
}

bool bloody_open(const unsigned char *address, size_t size) {
  g_autofree char *uri = g_strndup((const char *)address, size);
  return g_app_info_launch_default_for_uri(uri, NULL, NULL);
}

size_t bloody_font_for(uint32_t character, unsigned char *path, size_t room) {
  FcCharSet *wanted = FcCharSetCreate();
  FcPattern *pattern = FcPatternCreate();
  FcCharSetAddChar(wanted, character);
  FcPatternAddCharSet(pattern, FC_CHARSET, wanted);
  FcPatternAddBool(pattern, FC_COLOR, FcFalse);
  FcPatternAddString(pattern, FC_FAMILY, (const FcChar8 *)"sans-serif");
  FcConfigSubstitute(NULL, pattern, FcMatchPattern);
  FcDefaultSubstitute(pattern);
  FcResult result;
  FcPattern *found = FcFontMatch(NULL, pattern, &result);
  FcCharSet *covered = NULL;
  FcChar8 *file = NULL;
  size_t size = 0;
  if (found && FcPatternGetCharSet(found, FC_CHARSET, 0, &covered) == FcResultMatch && FcCharSetHasChar(covered, character) &&
      FcPatternGetString(found, FC_FILE, 0, &file) == FcResultMatch && strlen((const char *)file) <= room) {
    size = strlen((const char *)file);
    memcpy(path, file, size);
  }
  if (found)
    FcPatternDestroy(found);
  FcPatternDestroy(pattern);
  FcCharSetDestroy(wanted);
  return size;
}

enum { DAY_AND_MONTH, DAY_MONTH_AND_TIME, TIME, WEEKDAY_AND_TIME, DAY_AND_LONG_MONTH };
uint64_t bloody_date(uint64_t at, uint64_t style, unsigned char *out, size_t room) {
  static const char *const formats[] = {"%-d %b", "%-d %B, %H:%M", "%H:%M", "%A at %H:%M", "%-d %B"};
  time_t when = (time_t)at;
  struct tm local;
  if (style >= G_N_ELEMENTS(formats) || !localtime_r(&when, &local))
    return 0;
  return strftime((char *)out, room, formats[style], &local);
}

bool bloody_same_day(uint64_t a, uint64_t b) {
  time_t first = (time_t)a, second = (time_t)b;
  struct tm x, y;
  return localtime_r(&first, &x) && localtime_r(&second, &y) && x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

static const char portal[] = "org.freedesktop.portal.Desktop", portal_path[] = "/org/freedesktop/portal/desktop",
                  portal_settings[] = "org.freedesktop.portal.Settings";
static const char appearance[] = "org.freedesktop.appearance", interface[] = "org.gnome.desktop.interface";
static int told = -1;

static void tell(const char *space, const char *key, GVariant *value) {
  g_autoptr(GVariant) inner = g_variant_ref(value);
  while (g_variant_is_of_type(inner, G_VARIANT_TYPE_VARIANT)) {
    g_autoptr(GVariant) outer = inner;
    inner = g_variant_get_variant(outer);
  }
  char change = 0;
  if (!strcmp(space, appearance) && !strcmp(key, "color-scheme") && g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32))
    change = g_variant_get_uint32(inner) == 1 ? 'd' : 'l';
  else if (!strcmp(space, interface) && !strcmp(key, "enable-animations") && g_variant_is_of_type(inner, G_VARIANT_TYPE_BOOLEAN))
    change = g_variant_get_boolean(inner) ? 'm' : 's';
  if (change && write(told, &change, 1) < 0)
    g_warning("Could not pass on a desktop setting");
}

static void setting_changed(GDBusConnection *bus, const char *sender, const char *path, const char *name,
                            const char *signal, GVariant *args, gpointer unused) {
  const char *space, *key;
  g_autoptr(GVariant) value = NULL;
  if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(ssv)")))
    return;
  g_variant_get(args, "(&s&s@v)", &space, &key, &value);
  tell(space, key, value);
}

static void *follow(void *unused) {
  g_autoptr(GMainContext) context = g_main_context_new();
  g_main_context_push_thread_default(context);
  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (bus) {
    g_dbus_connection_signal_subscribe(bus, portal, portal_settings, "SettingChanged", portal_path, NULL,
                                       G_DBUS_SIGNAL_FLAGS_NONE, setting_changed, NULL, NULL);
    const char *const asked[][2] = {{appearance, "color-scheme"}, {interface, "enable-animations"}};
    for (guint i = 0; i < G_N_ELEMENTS(asked); i++) {
      g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
          bus, portal, portal_path, portal_settings, "Read", g_variant_new("(ss)", asked[i][0], asked[i][1]),
          NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
      g_autoptr(GVariant) value = reply ? g_variant_get_child_value(reply, 0) : NULL;
      if (value)
        tell(asked[i][0], asked[i][1], value);
    }
  }
  if (write(told, "k", 1) < 0 || !bus)
    return NULL;
  for (;;)
    g_main_context_iteration(context, TRUE);
}

int bloody_follow_desktop(void) {
  int ends[2];
  if (pipe2(ends, O_CLOEXEC | O_NONBLOCK))
    return -1;
  told = ends[1];
  g_thread_unref(g_thread_new("desktop-settings", follow, NULL));
  return ends[0];
}

static bool software_drawing;

static bool only_uncertified_drivers_reach_the_gpu(void) { return !access("/dev/dxg", F_OK); }

WGPUInstance wgpuCreateInstance(const WGPUInstanceDescriptor *wanted) {
  WGPUInstance (*create)(const WGPUInstanceDescriptor *) = dlsym(RTLD_NEXT, "wgpuCreateInstance");
  if (!only_uncertified_drivers_reach_the_gpu())
    return create(wanted);
  WGPUInstanceDescriptor allowing = *wanted;
  WGPUInstanceExtras extras = {.chain = {.next = wanted->nextInChain, .sType = (WGPUSType)WGPUSType_InstanceExtras},
                               .backends = WGPUInstanceBackend_Vulkan,
                               .flags = WGPUInstanceFlag_AllowUnderlyingNoncompliantAdapter};
  allowing.nextInChain = &extras.chain;
  return create(&allowing);
}

WGPUFuture wgpuAdapterRequestDevice(WGPUAdapter adapter, const WGPUDeviceDescriptor *wanted, WGPURequestDeviceCallbackInfo then) {
  WGPUFuture (*request)(WGPUAdapter, const WGPUDeviceDescriptor *, WGPURequestDeviceCallbackInfo) =
      dlsym(RTLD_NEXT, "wgpuAdapterRequestDevice");
  WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
  if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
    software_drawing = info.adapterType == WGPUAdapterType_CPU;
    wgpuAdapterInfoFreeMembers(info);
  }
  return request(adapter, wanted, then);
}

bool bloody_draws_in_software(void) { return software_drawing; }

enum { SHOW_WINDOW_MENU = 4, MOVE = 5, RESIZE = 6, SET_MAXIMIZED = 9, UNSET_MAXIMIZED = 10, SET_MINIMIZED = 13 };
enum { STATE_MAXIMIZED = 1, POINTER_SIZE = 24 };

typedef struct {
  void (*configure)(void *, struct wl_proxy *, int32_t, int32_t, struct wl_array *);
  void (*close)(void *, struct wl_proxy *);
} ToplevelListener;

static bool desktop_draws_pointer = true, desktop_draws_frame = true;
static struct {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct wl_seat *seat;
  struct wl_pointer *pointer;
  uint32_t seat_name, entered, pressed;
  bool inside;
  int32_t x, y;
  struct wl_cursor_theme *theme;
  struct wl_surface *picture;
  int32_t scale;
  uint64_t look;
  struct wl_proxy *toplevel;
  ToplevelListener blood, ours;
  bool maximized;
  int32_t width, height;
} window;

static void configured(void *data, struct wl_proxy *toplevel, int32_t width, int32_t height, struct wl_array *states) {
  bool was_maximized = window.maximized;
  window.maximized = false;
  const uint32_t *state;
  wl_array_for_each(state, states) window.maximized |= *state == STATE_MAXIMIZED;
  if (was_maximized && !window.maximized && !width && !height) {
    width = window.width;
    height = window.height;
  }
  window.blood.configure(data, toplevel, width, height, states);
}

struct wl_display *wl_display_connect(const char *name) {
  struct wl_display *(*connect)(const char *) = dlsym(RTLD_NEXT, "wl_display_connect");
  struct wl_display *display = connect(name);
  if (!window.display)
    window.display = display;
  return display;
}

static void ask_window(uint32_t request) {
  wl_proxy_marshal_flags(window.toplevel, request, NULL, wl_proxy_get_version(window.toplevel), 0);
}

int wl_proxy_add_listener(struct wl_proxy *proxy, void (**listener)(void), void *data) {
  int (*add)(struct wl_proxy *, void (**)(void), void *) = dlsym(RTLD_NEXT, "wl_proxy_add_listener");
  if (strcmp(wl_proxy_get_class(proxy), "xdg_toplevel"))
    return add(proxy, listener, data);
  window.toplevel = proxy;
  memcpy(&window.blood, listener, sizeof window.blood);
  window.ours = (ToplevelListener){configured, window.blood.close};
  if (window.maximized && !desktop_draws_frame)
    ask_window(SET_MAXIMIZED);
  return add(proxy, (void (**)(void)) & window.ours, data);
}

static void offered(void *data, struct wl_registry *registry, uint32_t name, const char *kind, uint32_t version) {
  desktop_draws_pointer |= !strcmp(kind, "wp_cursor_shape_manager_v1");
  desktop_draws_frame |= !strcmp(kind, "zxdg_decoration_manager_v1");
}
static void withdrawn(void *data, struct wl_registry *registry, uint32_t name) {}

void bloody_meet_desktop(bool maximized) {
  static const struct wl_registry_listener listener = {offered, withdrawn};
  struct wl_display *display = g_getenv("WAYLAND_DISPLAY") ? wl_display_connect(NULL) : NULL;
  if (!display)
    return;
  desktop_draws_pointer = desktop_draws_frame = false;
  struct wl_registry *registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &listener, NULL);
  wl_display_roundtrip(display);
  wl_registry_destroy(registry);
  wl_display_disconnect(display);
  window.display = NULL;
  window.maximized = maximized;
}

static struct wl_cursor *cursor_for(uint64_t look) {
  static const char *const names[][3] = {
      {"default", "left_ptr"},
      {"text", "xterm"},
      {"col-resize", "ew-resize", "sb_h_double_arrow"},
      {"ns-resize", "size_ver", "sb_v_double_arrow"},
      {"ew-resize", "size_hor", "sb_h_double_arrow"},
      {"nwse-resize", "size_fdiag", "top_left_corner"},
      {"nesw-resize", "size_bdiag", "top_right_corner"},
      {"pointer", "hand2", "hand1"},
  };
  for (size_t i = 0; look < G_N_ELEMENTS(names) && i < G_N_ELEMENTS(names[0]) && names[look][i]; i++) {
    struct wl_cursor *found = wl_cursor_theme_get_cursor(window.theme, names[look][i]);
    if (found)
      return found;
  }
  return NULL;
}

static void draw_pointer(void) {
  if (desktop_draws_pointer || !window.inside || !window.pointer || !window.theme)
    return;
  struct wl_cursor *cursor = cursor_for(window.look);
  if (!cursor)
    return;
  struct wl_cursor_image *image = cursor->images[0];
  int32_t scale = image->width % (uint32_t)window.scale || image->height % (uint32_t)window.scale ? 1 : window.scale;
  wl_surface_set_buffer_scale(window.picture, scale);
  wl_surface_attach(window.picture, wl_cursor_image_get_buffer(image), 0, 0);
  wl_surface_damage(window.picture, 0, 0, INT32_MAX, INT32_MAX);
  wl_surface_commit(window.picture);
  wl_pointer_set_cursor(window.pointer, window.entered, window.picture, (int32_t)image->hotspot_x / scale,
                        (int32_t)image->hotspot_y / scale);
  wl_display_flush(window.display);
}

static void entered(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
  window.entered = serial;
  window.inside = true;
  window.x = wl_fixed_to_int(x);
  window.y = wl_fixed_to_int(y);
  draw_pointer();
}
static void left(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface) {
  window.inside = false;
}
static void moved(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
  window.x = wl_fixed_to_int(x);
  window.y = wl_fixed_to_int(y);
}
static void pressed(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
  if (state == WL_POINTER_BUTTON_STATE_PRESSED)
    window.pressed = serial;
}
static void scrolled(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t by) {}

static void drop_pointer(void) {
  if (window.pointer)
    wl_pointer_destroy(window.pointer);
  window.pointer = NULL;
  window.inside = false;
}

static void has(void *data, struct wl_seat *seat, uint32_t capabilities) {
  static const struct wl_pointer_listener listener = {
      .enter = entered, .leave = left, .motion = moved, .button = pressed, .axis = scrolled};
  if (!(capabilities & WL_SEAT_CAPABILITY_POINTER)) {
    drop_pointer();
  } else if (!window.pointer) {
    window.pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(window.pointer, &listener, NULL);
  }
}

static void arrived(void *data, struct wl_registry *registry, uint32_t name, const char *kind, uint32_t version) {
  static const struct wl_seat_listener listener = {.capabilities = has};
  if (!strcmp(kind, "wl_compositor") && !window.compositor && version >= 3) {
    window.compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 3);
  } else if (!strcmp(kind, "wl_shm") && !window.shm) {
    window.shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  } else if (!strcmp(kind, "wl_seat") && !window.seat) {
    window.seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    window.seat_name = name;
    wl_seat_add_listener(window.seat, &listener, NULL);
  }
}
static void departed(void *data, struct wl_registry *registry, uint32_t name) {
  if (!window.seat || name != window.seat_name)
    return;
  drop_pointer();
  wl_seat_destroy(window.seat);
  window.seat = NULL;
}

bool bloody_join_window(void) {
  static const struct wl_registry_listener listener = {arrived, departed};
  if (!window.toplevel || (desktop_draws_pointer && desktop_draws_frame))
    return false;
  window.registry = wl_display_get_registry(window.display);
  wl_registry_add_listener(window.registry, &listener, NULL);
  wl_display_flush(window.display);
  return !desktop_draws_frame;
}

bool bloody_point(uint64_t look, float scale) {
  int32_t whole = scale > 1 ? (int32_t)(scale + 0.99f) : 1;
  window.look = look;
  if (desktop_draws_pointer)
    return true;
  if (!window.shm || !window.compositor)
    return false;
  if (!window.picture)
    window.picture = wl_compositor_create_surface(window.compositor);
  if (!window.theme || whole != window.scale) {
    const char *size = g_getenv("XCURSOR_SIZE");
    int wanted = size ? atoi(size) : 0;
    struct wl_cursor_theme *old = window.theme;
    window.scale = whole;
    window.theme = wl_cursor_theme_load(g_getenv("XCURSOR_THEME"), (wanted > 0 ? wanted : POINTER_SIZE) * whole, window.shm);
    draw_pointer();
    if (old)
      wl_cursor_theme_destroy(old);
  } else {
    draw_pointer();
  }
  return window.theme;
}

bool bloody_window_maximized(float width, float height) {
  window.width = (int32_t)width;
  window.height = (int32_t)height;
  return window.maximized;
}

void bloody_ask_window(uint64_t what, uint32_t edge) {
  enum { TO_MINIMIZE, TO_MAXIMIZE, TO_MOVE, TO_RESIZE, FOR_MENU };
  uint32_t version = window.toplevel ? wl_proxy_get_version(window.toplevel) : 0;
  if (!window.toplevel || (what > TO_MAXIMIZE && !window.seat))
    return;
  if (what == TO_MINIMIZE)
    ask_window(SET_MINIMIZED);
  else if (what == TO_MAXIMIZE)
    ask_window(window.maximized ? UNSET_MAXIMIZED : SET_MAXIMIZED);
  else if (what == TO_MOVE)
    wl_proxy_marshal_flags(window.toplevel, MOVE, NULL, version, 0, window.seat, window.pressed);
  else if (what == TO_RESIZE)
    wl_proxy_marshal_flags(window.toplevel, RESIZE, NULL, version, 0, window.seat, window.pressed, edge);
  else if (what == FOR_MENU)
    wl_proxy_marshal_flags(window.toplevel, SHOW_WINDOW_MENU, NULL, version, 0, window.seat, window.pressed, window.x, window.y);
  wl_display_flush(window.display);
}
