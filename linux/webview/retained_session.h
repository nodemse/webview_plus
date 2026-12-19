#pragma once
#include "webview_plus_plugin_private.h"
WebKitWebView* retained_webview_new(WebKitUserContentManager*, FlValue*);
void retained_webview_connect(LinuxWebview*, FlValue*);
gboolean retained_webview_method(LinuxWebview*, FlMethodCall*);

void retained_webview_disconnect(LinuxWebview*);
