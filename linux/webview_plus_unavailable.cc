#include "include/webview_plus/webview_plus_plugin.h"
#include <flutter_linux/flutter_linux.h>
#include <cstring>
struct _WebviewPlusPlugin { GObject parent_instance; };
G_DEFINE_TYPE(WebviewPlusPlugin, webview_plus_plugin, g_object_get_type())
static void webview_plus_plugin_class_init(WebviewPlusPluginClass*) {}
static void webview_plus_plugin_init(WebviewPlusPlugin*) {}
static void method(FlMethodChannel*, FlMethodCall* call, gpointer) {
  g_autoptr(FlMethodResponse) response = nullptr;
  if (strcmp(fl_method_call_get_name(call), "isAvailable") == 0)
    response = FL_METHOD_RESPONSE(fl_method_success_response_new(fl_value_new_bool(FALSE)));
  else response = FL_METHOD_RESPONSE(fl_method_error_response_new("unavailable", "WebKitGTK 4.1 is not installed in this build", nullptr));
  fl_method_call_respond(call, response, nullptr);
}
void webview_plus_plugin_register_with_registrar(FlPluginRegistrar* registrar) {
  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  auto* channel = fl_method_channel_new(fl_plugin_registrar_get_messenger(registrar), "plugins.noam.me/webview_plus_linux", FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(channel, method, nullptr, nullptr);
  g_object_unref(channel);
}
