#include "webview/retained_session.h"
#include "common/method_channel_utils.h"
#include <glib/gstdio.h>
#include <dlfcn.h>
#include <map>
#include <vector>
#include <string>

namespace {
struct State {
  std::string permissions;
  std::map<int, WebKitNotification*> notifications;
  guint generation = 0;
  ~State() { for (auto& n : notifications) g_object_unref(n.second); }
};
struct Context { WebKitWebContext* value; int views; };
std::map<std::string, Context>& contexts() {
  static auto* registry = new std::map<std::string, Context>();
  return *registry;
}
void release_context(gpointer data, GObject*) {
  auto* folder = static_cast<std::string*>(data);
  auto it = contexts().find(*folder);
  if (it != contexts().end() && --it->second.views == 0) {
    g_object_unref(it->second.value);
    contexts().erase(it);
  }
  delete folder;
}
State* state(LinuxWebview* view) {
  return static_cast<State*>(g_object_get_data(G_OBJECT(view->web_view), "retained-session"));
}
std::string origin(LinuxWebview* view) {
  const char* uri = webkit_web_view_get_uri(view->web_view);
  if (!uri) return {};
  WebKitSecurityOrigin* value = webkit_security_origin_new_for_uri(uri);
  gchar* text = webkit_security_origin_to_string(value);
  std::string result = text ? text : "";
  g_free(text);
  webkit_security_origin_unref(value);
  return result;
}
std::string group(const std::string& address) {
  gchar* hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, address.c_str(), -1);
  std::string key = hash;
  g_free(hash);
  return key;
}
GKeyFile* ledger(const std::string& path) {
  auto* file = g_key_file_new();
  if (!path.empty()) g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_NONE, nullptr);
  return file;
}
GKeyFile* ledger(State* s) { return ledger(s->permissions); }
void persist(const std::string& path, GKeyFile* file) {
  if (path.empty()) return;
  gsize size = 0;
  gchar* data = g_key_file_to_data(file, &size, nullptr);
  g_autoptr(GError) error = nullptr;
  if (!g_file_set_contents_full(path.c_str(), data, size,
      static_cast<GFileSetContentsFlags>(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE), 0600, &error))
    g_warning("Cannot persist WebKit site permissions: %s", error->message);
  g_free(data);
}
void persist(State* s, GKeyFile* file) { persist(s->permissions, file); }

void remember_origin(GKeyFile* file, const std::string& address) {
  // Keep the hashed groups used by earlier builds, while retaining enough
  // information to initialize WebKit's per-origin Notification.permission map.
  g_key_file_set_string(file, group(address).c_str(), "origin", address.c_str());
}
void initialize_notifications(WebKitWebContext* context, gpointer) {
  auto* path = static_cast<std::string*>(g_object_get_data(G_OBJECT(context), "retained-permissions"));
  if (!path) return;
  auto* file = ledger(*path);
  g_auto(GStrv) groups = g_key_file_get_groups(file, nullptr);
  GList* allowed = nullptr;
  GList* denied = nullptr;
  for (gchar** key = groups; key && *key; ++key) {
    g_autofree gchar* address = g_key_file_get_string(file, *key, "origin", nullptr);
    if (!address || !g_str_has_prefix(address, "https://") || group(address) != *key ||
        !g_key_file_has_key(file, *key, "notification", nullptr)) continue;
    auto* security = webkit_security_origin_new_for_uri(address);
    if (g_key_file_get_boolean(file, *key, "notification", nullptr)) allowed = g_list_prepend(allowed, security);
    else denied = g_list_prepend(denied, security);
  }
  webkit_web_context_initialize_notification_permissions(context, allowed, denied);
  for (auto* item = allowed; item; item = item->next)
    webkit_security_origin_unref(static_cast<WebKitSecurityOrigin*>(item->data));
  for (auto* item = denied; item; item = item->next)
    webkit_security_origin_unref(static_cast<WebKitSecurityOrigin*>(item->data));
  g_list_free(allowed);
  g_list_free(denied);
  g_key_file_unref(file);
}
void migrate_known_origin(WebKitWebContext* context, const char* uri) {
  auto* path = static_cast<std::string*>(g_object_get_data(G_OBJECT(context), "retained-permissions"));
  if (!path || !uri) return;
  auto* security = webkit_security_origin_new_for_uri(uri);
  g_autofree gchar* address = webkit_security_origin_to_string(security);
  webkit_security_origin_unref(security);
  if (!address || !g_str_has_prefix(address, "https://")) return;
  auto* file = ledger(*path);
  const auto key = group(address);
  if (g_key_file_has_group(file, key.c_str()) && !g_key_file_has_key(file, key.c_str(), "origin", nullptr)) {
    remember_origin(file, address);
    persist(*path, file);
  }
  g_key_file_unref(file);
}

void notification_event(LinuxWebview* view, int id, WebKitNotification* n, bool closed) {
  if (view->disposed) return;
  g_autoptr(FlValue) args = fl_value_new_map();
  fl_value_set_string_take(args, "id", fl_value_new_int(id));
  fl_value_set_string_take(args, "origin", fl_value_new_string(origin(view).c_str()));
  fl_value_set_string_take(args, "title", closed ? fl_value_new_null() : fl_value_new_string(webkit_notification_get_title(n)));
  fl_value_set_string_take(args, "body", closed ? fl_value_new_null() : fl_value_new_string(webkit_notification_get_body(n)));
  fl_method_channel_invoke_method(view->channel, "onNotification", args, nullptr, nullptr, nullptr);
}
void clear_notifications(LinuxWebview* view) {
  auto* s = state(view);
  auto notifications = std::move(s->notifications);
  s->notifications.clear();
  for (auto& n : notifications) {
    g_signal_handlers_disconnect_by_data(n.second, view);
    notification_event(view, n.first, n.second, true);
    webkit_notification_close(n.second);
    g_object_unref(n.second);
  }
}
void closed_notification(WebKitNotification* n, gpointer data) {
  auto* view = static_cast<LinuxWebview*>(data);
  auto* s = state(view);
  for (auto it=s->notifications.begin(); it!=s->notifications.end(); ++it) {
    if (it->second != n) continue;
    int id=it->first;
    s->notifications.erase(it);
    notification_event(view, id, n, true);
    g_signal_handlers_disconnect_by_data(n, view);
    g_object_unref(n);
    break;
  }
}
gboolean show_notification(WebKitWebView*, WebKitNotification* n, gpointer data) {
  auto* view = static_cast<LinuxWebview*>(data);
  auto* s = state(view);
  static int next = 400000;
  if (s->notifications.size() >= 128) clear_notifications(view);
  int id = ++next;
  s->notifications[id] = WEBKIT_NOTIFICATION(g_object_ref(n));
  g_signal_connect(n, "closed", G_CALLBACK(closed_notification), view);
  notification_event(view, id, n, false);
  return TRUE; // Flutter presents the only system notification.
}
struct Permission {
  LinuxWebview* view;
  WebKitPermissionRequest* request;
  std::string origin;
  std::vector<std::string> resources;
  guint generation;
};
void permission_finished(GObject* object, GAsyncResult* result, gpointer data) {
  auto* ctx = static_cast<Permission*>(data);
  g_autoptr(GError) error = nullptr;
  g_autoptr(FlMethodResponse) response = fl_method_channel_invoke_method_finish(FL_METHOD_CHANNEL(object), result, &error);
  bool current = !ctx->view->disposed && state(ctx->view)->generation == ctx->generation && origin(ctx->view) == ctx->origin;
  FlValue* value = response && FL_IS_METHOD_SUCCESS_RESPONSE(response) ? fl_method_success_response_get_result(FL_METHOD_SUCCESS_RESPONSE(response)) : nullptr;
  bool decided = current && value && fl_value_get_type(value) == FL_VALUE_TYPE_BOOL;
  bool allow = decided && fl_value_get_bool(value);
  if (decided) {
    auto* s = state(ctx->view);
    auto* file = ledger(s);
    for (auto& r : ctx->resources) g_key_file_set_boolean(file, group(ctx->origin).c_str(), r.c_str(), allow);
    remember_origin(file, ctx->origin);
    persist(s, file);
    g_key_file_unref(file);
  }
  if (allow) webkit_permission_request_allow(ctx->request);
  else webkit_permission_request_deny(ctx->request);
  g_object_unref(ctx->request);
  linux_webview_unref(ctx->view);
  delete ctx;
}
void permission_release(Permission* ctx) {
  g_object_unref(ctx->request);
  linux_webview_unref(ctx->view);
  delete ctx;
}
void permission_decide(Permission* ctx) {
  auto* view = ctx->view;
  auto* request = ctx->request;
  const auto& address = ctx->origin;
  const auto& resources = ctx->resources;
  auto* s = state(view);
  auto* file = ledger(s);
  bool granted = true, denied = false;
  for (auto& r : resources) {
    bool exists = g_key_file_has_key(file, group(address).c_str(), r.c_str(), nullptr);
    bool allowed = exists && g_key_file_get_boolean(file, group(address).c_str(), r.c_str(), nullptr);
    granted &= allowed;
    denied |= exists && !allowed;
  }
  if ((granted || denied) && !g_key_file_has_key(file, group(address).c_str(), "origin", nullptr)) {
    remember_origin(file, address);
    persist(s, file);
  }
  g_key_file_unref(file);
  if (granted || denied) {
    if (granted) webkit_permission_request_allow(request); else webkit_permission_request_deny(request);
    permission_release(ctx);
    return;
  }
  g_autoptr(FlValue) args = fl_value_new_map();
  fl_value_set_string_take(args, "origin", fl_value_new_string(address.c_str()));
  auto* list = fl_value_new_list();
  for (auto& r : resources) fl_value_append_take(list, fl_value_new_string(r.c_str()));
  fl_value_set_string_take(args, "resources", list);
  fl_method_channel_invoke_method(view->channel, "onLinuxPermissionRequested", args, nullptr, permission_finished, ctx);
}
bool notification_frames_are_protected() {
  // Notification::requestPermission gained the top-origin check in 2.52.
  // Older runtimes must retain the conservative frame inventory policy.
  return webkit_get_major_version() > 2 ||
      (webkit_get_major_version() == 2 && webkit_get_minor_version() >= 52);
}
void media_scope_finished(GObject* object, GAsyncResult* result, gpointer data) {
  auto* ctx = static_cast<Permission*>(data);
  g_autoptr(GError) error = nullptr;
  auto* reply = webkit_web_view_send_message_to_page_finish(WEBKIT_WEB_VIEW(object), result, &error);
  gboolean safe = FALSE;
  const gchar* top = nullptr;
  auto* value = reply ? webkit_user_message_get_parameters(reply) : nullptr;
  if (value && g_variant_is_of_type(value, G_VARIANT_TYPE("(bs)"))) g_variant_get(value, "(b&s)", &safe, &top);
  bool current = !ctx->view->disposed && state(ctx->view)->generation == ctx->generation && origin(ctx->view) == ctx->origin;
  // WebCore rejects cross-origin iframe notification requests itself (see
  // Notification::requestPermission). Unrelated frames must not suppress a
  // top-origin notification prompt. Media still requires the strict inventory.
  bool notification = notification_frames_are_protected() && ctx->resources.size() == 1 && ctx->resources.front() == "notification";
  if ((safe || notification) && top && ctx->origin == top && current) permission_decide(ctx);
  else { webkit_permission_request_deny(ctx->request); permission_release(ctx); }
  if (reply) g_object_unref(reply);
}
gboolean permission_request(WebKitWebView*, WebKitPermissionRequest* request, gpointer data) {
  auto* view = static_cast<LinuxWebview*>(data);
  std::vector<std::string> resources;
  if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(request)) resources.push_back("notification");
  else if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(request)) {
    auto* media = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request);
    if (webkit_user_media_permission_is_for_audio_device(media)) resources.push_back("microphone");
    if (webkit_user_media_permission_is_for_video_device(media)) resources.push_back("camera");
  }
  std::string address = origin(view);
  if (resources.empty() || address.compare(0, 8, "https://") != 0) {
    webkit_permission_request_deny(request);
    return TRUE;
  }
  auto* ctx = new Permission{linux_webview_ref(view), WEBKIT_PERMISSION_REQUEST(g_object_ref(request)), address, resources, state(view)->generation};
  {
    auto* message = webkit_user_message_new("webview-plus-media-scope", nullptr);
    webkit_web_view_send_message_to_page(view->web_view, message, nullptr, media_scope_finished, ctx);
  }
  return TRUE;
}

struct PermissionQuery {
  LinuxWebview* view;
  WebKitPermissionStateQuery* query;
  std::string address;
  std::string resource;
  guint generation;
};
void query_scope_finished(GObject* object, GAsyncResult* result, gpointer data) {
  auto* ctx = static_cast<PermissionQuery*>(data);
  g_autoptr(GError) error = nullptr;
  auto* reply = webkit_web_view_send_message_to_page_finish(WEBKIT_WEB_VIEW(object), result, &error);
  gboolean safe = FALSE;
  const gchar* top = nullptr;
  auto* value = reply ? webkit_user_message_get_parameters(reply) : nullptr;
  if (value && g_variant_is_of_type(value, G_VARIANT_TYPE("(bs)"))) g_variant_get(value, "(b&s)", &safe, &top);
  WebKitPermissionState permission = WEBKIT_PERMISSION_STATE_DENIED;
  if (!ctx->view->disposed && state(ctx->view)->generation == ctx->generation && (safe || (notification_frames_are_protected() && ctx->resource == "notification")) && top &&
      ctx->address == top && origin(ctx->view) == ctx->address) {
    auto* file = ledger(state(ctx->view));
    permission = WEBKIT_PERMISSION_STATE_PROMPT;
    if (g_key_file_has_key(file, group(ctx->address).c_str(), ctx->resource.c_str(), nullptr))
      permission = g_key_file_get_boolean(file, group(ctx->address).c_str(), ctx->resource.c_str(), nullptr) ? WEBKIT_PERMISSION_STATE_GRANTED : WEBKIT_PERMISSION_STATE_DENIED;
    g_key_file_unref(file);
  }
  webkit_permission_state_query_finish(ctx->query, permission);
  webkit_permission_state_query_unref(ctx->query);
  linux_webview_unref(ctx->view);
  if (reply) g_object_unref(reply);
  delete ctx;
}
gboolean query_permission(WebKitWebView*, WebKitPermissionStateQuery* query, gpointer data) {
  auto* view = static_cast<LinuxWebview*>(data);
  auto* security = webkit_permission_state_query_get_security_origin(query);
  gchar* address = webkit_security_origin_to_string(security);
  const gchar* name = webkit_permission_state_query_get_name(query);
  if (g_str_equal(name, "notifications")) name = "notification";
  auto* ctx = new PermissionQuery{linux_webview_ref(view), webkit_permission_state_query_ref(query), address, name, state(view)->generation};
  g_free(address);
  auto* message = webkit_user_message_new("webview-plus-media-scope", nullptr);
  webkit_web_view_send_message_to_page(view->web_view, message, nullptr, query_scope_finished, ctx);
  return TRUE;
}

void navigation(WebKitWebView*, WebKitLoadEvent event, gpointer data) {
  if (event != WEBKIT_LOAD_STARTED) return;
  auto* view = static_cast<LinuxWebview*>(data);
  state(view)->generation++;
  clear_notifications(view);
}
} // namespace

WebKitWebView* retained_webview_new(WebKitUserContentManager* manager, FlValue* params) {
  const gchar* folder = map_lookup_string(params, "userDataFolder");
  if (!folder || !g_path_is_absolute(folder))
    return WEBKIT_WEB_VIEW(webkit_web_view_new_with_user_content_manager(manager));
  // Reuse a context for all sites in the same profile; distinct profiles never share one.
  auto it = contexts().find(folder);
  WebKitWebContext* context;
  if (it != contexts().end()) { context = it->second.value; it->second.views++; }
  else {
    g_mkdir_with_parents(folder, 0700);
    g_chmod(folder, 0700);
    std::string cache = std::string(folder) + "/cache";
    auto* data = webkit_website_data_manager_new("base-data-directory", folder, "base-cache-directory", cache.c_str(), nullptr);
    context = webkit_web_context_new_with_website_data_manager(data);
    g_object_set_data_full(G_OBJECT(context), "retained-permissions", new std::string(std::string(folder) + "/permissions.ini"),
                          [](gpointer value) { delete static_cast<std::string*>(value); });
    g_signal_connect(context, "initialize-notification-permissions", G_CALLBACK(initialize_notifications), nullptr);
    Dl_info module = {};
    if (dladdr(reinterpret_cast<void*>(retained_webview_new), &module) && module.dli_fname) {
      gchar* lib = g_path_get_dirname(module.dli_fname);
      gchar* extensions = g_build_filename(lib, "webview-plus-extensions", nullptr);
      webkit_web_context_set_web_extensions_directory(context, extensions);
      g_free(extensions);
      g_free(lib);
    }
    g_object_unref(data);
    std::string cookies = std::string(folder) + "/cookies.sqlite";
    webkit_cookie_manager_set_persistent_storage(webkit_web_context_get_cookie_manager(context), cookies.c_str(), WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    contexts().emplace(folder, Context{context, 1});
  }
  const char* initial = map_lookup_string(params, "initialUrl");
  if (!initial) initial = map_lookup_string(map_lookup(params, "initialData"), "baseUrl");
  migrate_known_origin(context, initial);
  auto* view = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", context, "user-content-manager", manager, nullptr));
  g_object_weak_ref(G_OBJECT(view), release_context, new std::string(folder));
  return view;
}
void retained_webview_connect(LinuxWebview* view, FlValue* params) {
  if (!map_lookup_bool(params, "retainedSession", FALSE)) return;
  auto* s = new State();
  if (const char* path = map_lookup_string(params, "userDataFolder")) s->permissions = std::string(path) + "/permissions.ini";
  g_object_set_data_full(G_OBJECT(view->web_view), "retained-session", s, [](gpointer value) { delete static_cast<State*>(value); });
  g_signal_connect(view->web_view, "permission-request", G_CALLBACK(permission_request), view);
  g_signal_connect(view->web_view, "query-permission-state", G_CALLBACK(query_permission), view);
  g_signal_connect(view->web_view, "show-notification", G_CALLBACK(show_notification), view);
  g_signal_connect(view->web_view, "load-changed", G_CALLBACK(navigation), view);
}
gboolean retained_webview_method(LinuxWebview* view, FlMethodCall* call) {
  if (!state(view)) return FALSE;
  const char* method = fl_method_call_get_name(call);
  FlValue* args = fl_method_call_get_args(call);
  auto* s = state(view);
  if (g_str_equal(method, "closeNotification")) {
    int id = fl_value_get_type(args) == FL_VALUE_TYPE_INT ? fl_value_get_int(args) : -1;
    auto it = s->notifications.find(id);
    if (it != s->notifications.end()) webkit_notification_close(it->second);
  } else if (g_str_equal(method, "dispatchNotificationClick")) {
    int id = fl_value_get_type(args) == FL_VALUE_TYPE_INT ? fl_value_get_int(args) : -1;
    auto it = s->notifications.find(id);
    if (it != s->notifications.end()) {
      auto* n = it->second;
      s->notifications.erase(it);
      g_signal_handlers_disconnect_by_data(n, view);
      webkit_notification_clicked(n);
      webkit_notification_close(n);
      g_object_unref(n);
    }
  } else if (g_str_equal(method, "sitePermissions")) {
    std::string address = origin(view);
    const char* requested = map_lookup_string(args, "origin");
    if (requested) address = requested;
    const char* resource = map_lookup_string(args, "resource");
    auto* file = ledger(s);
    if (resource && (g_str_equal(resource, "microphone") || g_str_equal(resource, "camera") || g_str_equal(resource, "notification"))) {
      bool allow = map_lookup_bool(args, "allow", FALSE);
      g_key_file_set_boolean(file, group(address).c_str(), resource, allow);
      remember_origin(file, address);
      persist(s, file);
      if (g_str_equal(resource, "notification")) {
        // Notification.permission is a WebProcess-local cache. A document
        // reload alone retains it, including a revoked grant. Relaunch this
        // process so initialize-notification-permissions seeds the new choice.
        webkit_web_view_terminate_web_process(view->web_view);
      }
      webkit_web_view_reload(view->web_view);
      if (!allow && g_str_equal(resource, "camera")) webkit_web_view_set_camera_capture_state(view->web_view, WEBKIT_MEDIA_CAPTURE_STATE_NONE);
      if (!allow && g_str_equal(resource, "microphone")) webkit_web_view_set_microphone_capture_state(view->web_view, WEBKIT_MEDIA_CAPTURE_STATE_NONE);
    }
    auto* reply = fl_value_new_map();
    fl_value_set_string_take(reply, "origin", fl_value_new_string(address.c_str()));
    int granted = 0;
    const char* resources[] = {"microphone", "camera", "notification"};
    for (int i=0;i<3;i++) if (g_key_file_get_boolean(file, group(address).c_str(), resources[i], nullptr)) granted |= 1<<i;
    fl_value_set_string_take(reply, "granted", fl_value_new_int(granted));
    g_key_file_unref(file);
    respond(call, success_response(reply));
    return TRUE;
  } else return FALSE;
  respond(call, success_response());
  return TRUE;
}

void retained_webview_disconnect(LinuxWebview* view) {
  if (view->web_view && state(view)) clear_notifications(view);
}
