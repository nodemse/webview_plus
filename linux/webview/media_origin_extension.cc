// WebKitGTK's UI permission request omits the requesting frame origin. Keep a
// native inventory of frame origins, before page scripts run. Media is allowed
// only when every frame belongs to the top-level HTTPS origin. Mixed-origin
// documents fail closed rather than borrowing a top-level persistent grant.
#include <webkit2/webkit-web-extension.h>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace {
struct Origins {
  std::map<guint64, std::string> frames;
  std::set<guint64> watched;
  std::string top;
  bool mixed = false;
};
std::shared_ptr<Origins> origins(WebKitWebPage* page) {
  auto* value = static_cast<std::shared_ptr<Origins>*>(g_object_get_data(G_OBJECT(page), "webview-plus-frame-origins"));
  if (!value) {
    value = new std::shared_ptr<Origins>(std::make_shared<Origins>());
    g_object_set_data_full(G_OBJECT(page), "webview-plus-frame-origins", value,
                          [](gpointer p) { delete static_cast<std::shared_ptr<Origins>*>(p); });
  }
  return *value;
}
struct FrameLifetime { std::weak_ptr<Origins> page; guint64 id; };
void frame_gone(gpointer data, GObject*) {
  auto* ctx = static_cast<FrameLifetime*>(data);
  if (auto page = ctx->page.lock()) {
    page->frames.erase(ctx->id);
    page->watched.erase(ctx->id);
  }
  delete ctx;
}
std::string frame_origin(WebKitFrame* frame) {
  auto* context = webkit_frame_get_js_context(frame);
  auto* value = jsc_context_evaluate(context, "self.origin", -1);
  gchar* text = jsc_value_to_string(value);
  std::string result = text ? text : "";
  g_free(text);
  g_object_unref(value);
  return result;
}
void window_cleared(WebKitScriptWorld*, WebKitWebPage* page, WebKitFrame* frame, gpointer) {
  auto frames = origins(page);
  const auto current = frame_origin(frame);
  if (webkit_frame_is_main_frame(frame)) { frames->frames.clear(); frames->top = current; frames->mixed = false; }
  if (current != frames->top) frames->mixed = true;
  const auto id = webkit_frame_get_id(frame);
  frames->frames[id] = current;
  if (frames->watched.insert(id).second)
    g_object_weak_ref(G_OBJECT(frame), frame_gone, new FrameLifetime{frames, id});
}
gboolean message(WebKitWebPage* page, WebKitUserMessage* request, gpointer) {
  if (!g_str_equal(webkit_user_message_get_name(request), "webview-plus-media-scope")) return FALSE;
  auto frames = origins(page);
  const auto& top = frames->top;
  bool safe = top.compare(0, 8, "https://") == 0 && !frames->frames.empty() && !frames->mixed;
  for (const auto& frame : frames->frames) safe &= frame.second == top;
  auto* reply = webkit_user_message_new("webview-plus-media-scope", g_variant_new("(bs)", safe, top.c_str()));
  webkit_user_message_send_reply(request, reply);
  return TRUE;
}
void page_created(WebKitWebExtension*, WebKitWebPage* page, gpointer) {
  g_signal_connect(page, "user-message-received", G_CALLBACK(message), nullptr);
}
}
extern "C" G_MODULE_EXPORT void webkit_web_extension_initialize(WebKitWebExtension* extension) {
  g_signal_connect(extension, "page-created", G_CALLBACK(page_created), nullptr);
  g_signal_connect(webkit_script_world_get_default(), "window-object-cleared", G_CALLBACK(window_cleared), nullptr);
}
