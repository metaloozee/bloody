/* A private session bus with a notification server that writes what it is told as JSON lines.
   "open ID TOKEN" on stdin acts as a click. */
#include <gio/gio.h>
#include <json-c/json.h>
#include <stdio.h>
#include <string.h>

#define INTERFACE "org.freedesktop.Notifications"
static GDBusConnection *bus;
static guint32 last;

static void line(struct json_object *o) {
  puts(json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
  fflush(stdout);
  json_object_put(o);
}
static void emit(const char *name, GVariant *arguments) {
  g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications", INTERFACE, name,
                                arguments, NULL);
}
static void called(GDBusConnection *c, const char *sender, const char *path, const char *interface,
                   const char *method, GVariant *in, GDBusMethodInvocation *call, gpointer unused) {
  struct json_object *o = json_object_new_object();
  json_object_object_add(o, "method", json_object_new_string(method));
  if (!strcmp(method, "GetCapabilities")) {
    const char *names[] = {"body", "actions", "body-markup", NULL};
    g_dbus_method_invocation_return_value(call, g_variant_new("(^as)", names));
  } else if (!strcmp(method, "Notify")) {
    const char *title, *body;
    g_autofree const char **actions = NULL;
    g_variant_get_child(in, 3, "&s", &title);
    g_variant_get_child(in, 4, "&s", &body);
    g_variant_get_child(in, 5, "^a&s", &actions);
    json_object_object_add(o, "id", json_object_new_int(++last));
    json_object_object_add(o, "title", json_object_new_string(title));
    json_object_object_add(o, "body", json_object_new_string(body));
    json_object_object_add(o, "action", json_object_new_string(actions[0] ? actions[0] : ""));
    g_dbus_method_invocation_return_value(call, g_variant_new("(u)", last));
  } else {
    guint32 id;
    g_variant_get(in, "(u)", &id);
    json_object_object_add(o, "id", json_object_new_int(id));
    g_dbus_method_invocation_return_value(call, NULL);
    emit("NotificationClosed", g_variant_new("(uu)", id, 3u));
  }
  line(o);
}
static gboolean clicked(GIOChannel *in, GIOCondition condition, gpointer loop) {
  char text[256], token[128] = "";
  guint32 id;
  if (!fgets(text, sizeof text, stdin)) {
    g_main_loop_quit(loop);
    return FALSE;
  }
  if (sscanf(text, "open %u %127s", &id, token) < 1)
    return TRUE;
  if (*token)
    emit("ActivationToken", g_variant_new("(us)", id, token));
  emit("ActionInvoked", g_variant_new("(us)", id, "default"));
  return TRUE;
}
int main(void) {
  static const char description[] =
      "<node><interface name='" INTERFACE "'>"
      "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
      "<method name='CloseNotification'><arg type='u' direction='in'/></method>"
      "<method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/>"
      "<arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/>"
      "<arg type='as' direction='in'/><arg type='a{sv}' direction='in'/>"
      "<arg type='i' direction='in'/><arg type='u' direction='out'/></method>"
      "</interface></node>";
  static const GDBusInterfaceVTable table = {called, NULL, NULL, {0}};
  g_autoptr(GTestDBus) private = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(private);
  bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  g_dbus_connection_set_exit_on_close(bus, FALSE);
  GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(description, NULL);
  g_dbus_connection_register_object(bus, "/org/freedesktop/Notifications", node->interfaces[0],
                                    &table, NULL, NULL, NULL);
  g_autoptr(GVariant) name = g_dbus_connection_call_sync(
      bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
      g_variant_new("(su)", INTERFACE, 0u), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
  if (!name)
    return 1;
  struct json_object *o = json_object_new_object();
  json_object_object_add(o, "address", json_object_new_string(g_test_dbus_get_bus_address(private)));
  line(o);
  setvbuf(stdin, NULL, _IONBF, 0);
  GMainLoop *loop = g_main_loop_new(NULL, FALSE);
  g_autoptr(GIOChannel) in = g_io_channel_unix_new(0);
  g_io_add_watch(in, G_IO_IN | G_IO_HUP, clicked, loop);
  g_main_loop_run(loop);
  g_object_unref(bus);
  g_test_dbus_down(private);
  return 0;
}
