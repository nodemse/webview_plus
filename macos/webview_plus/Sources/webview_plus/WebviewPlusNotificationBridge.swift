import FlutterMacOS
import UserNotifications
import WebKit

@available(macOS 11.0, *)
final class WebviewPlusNotificationBridge: NSObject, WKScriptMessageHandlerWithReply {
    private typealias Reply = (Any?, String?) -> Void
    private static let name = "WebviewPlusNotifications"
    private static var nextNotificationID = 0x40000000

    private weak var view: WKWebView?
    private let channel: FlutterMethodChannel
    private let profile: String?
    private let hasInteractiveViewport: () -> Bool
    private var temporaryDecisions: [String: String] = [:]
    private var notificationOrigins: [Int: String] = [:]
    private var requestingPermission = false
    private var permissionScript: WKUserScript?

    static func install(in view: WKWebView, channel: FlutterMethodChannel, profile: String?,
                        hasInteractiveViewport: @escaping () -> Bool = { true }) -> WebviewPlusNotificationBridge {
        let content = view.configuration.userContentController
        let bridge = WebviewPlusNotificationBridge(view: view, channel: channel, profile: profile,
                                                    hasInteractiveViewport: hasInteractiveViewport)
        content.addScriptMessageHandler(
            bridge,
            contentWorld: .page,
            name: name
        )
        return bridge
    }

    func preparePermissionScript(_ completion: @escaping () -> Void) {
        let saved = savedPermissions()
        guard saved.values.contains("granted") else {
            installPermissionScript(saved)
            completion()
            return
        }
        UNUserNotificationCenter.current().getNotificationSettings { settings in
            DispatchQueue.main.async {
                self.installPermissionScript(saved.mapValues {
                    $0 == "granted" ? Self.systemPermission(settings.authorizationStatus) : $0
                })
                completion()
            }
        }
    }

    private func savedPermissions() -> [String: String] {
        guard let profile else { return temporaryDecisions }
        let prefix = "webviewPlus.notifications.\(profile)."
        var saved: [String: String] = [:]
        for (key, value) in UserDefaults.standard.dictionaryRepresentation() where key.hasPrefix(prefix) {
            if let decision = value as? String, decision == "granted" || decision == "denied" {
                saved[String(key.dropFirst(prefix.count))] = decision
            }
        }
        return saved
    }

    private func installPermissionScript(_ permissions: [String: String]) {
        guard let content = view?.configuration.userContentController,
              let data = try? JSONSerialization.data(withJSONObject: permissions, options: [.sortedKeys]),
              let seed = String(data: data, encoding: .utf8) else { return }
        let source = Self.script(seed: seed)
        if permissionScript?.source == source { return }
        let replacement = WKUserScript(source: source, injectionTime: .atDocumentStart, forMainFrameOnly: true)
        if let previous = permissionScript {
            // Copy WebKit's live list before clearing it.
            let scripts = content.userScripts.map { $0.source == previous.source ? replacement : $0 }
            content.removeAllUserScripts()
            scripts.forEach(content.addUserScript)
        } else {
            content.addUserScript(replacement)
        }
        permissionScript = replacement
    }

    func dispatchClick(_ id: Int, completion: @escaping () -> Void) {
        guard let view, let origin = notificationOrigins[id], isCurrent(origin) else {
            completion()
            return
        }
        view.callAsyncJavaScript(
            "globalThis.webviewPlusDispatchNotificationClick?.(id)",
            arguments: ["id": id], in: nil, in: .page
        ) { _ in completion() }
    }

    private init(view: WKWebView, channel: FlutterMethodChannel, profile: String?,
                 hasInteractiveViewport: @escaping () -> Bool) {
        self.view = view
        self.channel = channel
        self.profile = profile
        self.hasInteractiveViewport = hasInteractiveViewport
    }

    func userContentController(
        _ userContentController: WKUserContentController,
        didReceive message: WKScriptMessage,
        replyHandler: @escaping (Any?, String?) -> Void
    ) {
        guard let view, message.webView === view, message.frameInfo.isMainFrame,
              let request = message.body as? [String: Any],
              let action = request["action"] as? String,
              let origin = Self.origin(from: message.frameInfo.securityOrigin) else {
            replyHandler(nil, "Notifications are unavailable for this frame.")
            return
        }

        if action == "status" {
            permission(for: origin) { replyHandler($0, nil) }
            return
        }
        guard isCurrent(origin) else {
            replyHandler(nil, "The notification origin is no longer active.")
            return
        }
        switch action {
        case "request":
            requestPermission(for: origin, reply: replyHandler)
        case "show":
            show(request, from: origin, reply: replyHandler)
        case "close":
            guard let id = request["id"] as? Int, notificationOrigins[id] == origin else {
                replyHandler(false, nil)
                return
            }
            notificationOrigins.removeValue(forKey: id)
            channel.invokeMethod("onNotification", arguments: ["id": id, "origin": origin]) { result in
                replyHandler(result as? Bool == true, nil)
            }
        default:
            replyHandler(nil, "Unknown notification operation.")
        }
    }

    static func origin(from securityOrigin: WKSecurityOrigin) -> String? {
        let scheme = securityOrigin.protocol
        let host = securityOrigin.host.lowercased()
        guard !host.isEmpty, scheme == "https" ||
                (scheme == "http" && ["localhost", "127.0.0.1", "[::1]", "::1"].contains(host)) else {
            return nil
        }
        var components = URLComponents()
        components.scheme = scheme
        components.host = host == "::1" ? "[::1]" : host
        let port = securityOrigin.port
        if port > 0 && port != (scheme == "https" ? 443 : 80) { components.port = port }
        return components.url?.absoluteString
    }

    static func isCurrent(_ origin: String, in view: WKWebView?) -> Bool {
        guard let url = view?.url,
              var components = URLComponents(url: url, resolvingAgainstBaseURL: false) else { return false }
        components.host = components.host?.lowercased()
        if components.port == (components.scheme == "https" ? 443 : 80) { components.port = nil }
        components.path = ""
        components.query = nil
        components.fragment = nil
        components.user = nil
        components.password = nil
        return components.url?.absoluteString == origin
    }

    private func isCurrent(_ origin: String) -> Bool { Self.isCurrent(origin, in: view) }

    private func siteDecision(for origin: String) -> String {
        if let profile {
            return UserDefaults.standard.string(forKey: "webviewPlus.notifications.\(profile).\(origin)") ?? "default"
        }
        return temporaryDecisions[origin] ?? "default"
    }

    private func save(_ decision: String, for origin: String) {
        if let profile {
            UserDefaults.standard.set(decision, forKey: "webviewPlus.notifications.\(profile).\(origin)")
        } else {
            temporaryDecisions[origin] = decision
        }
    }

    private func permission(for origin: String, completion: @escaping (String) -> Void) {
        let decision = siteDecision(for: origin)
        guard decision == "granted" else { completion(decision); return }
        UNUserNotificationCenter.current().getNotificationSettings { settings in
            DispatchQueue.main.async {
                completion(Self.systemPermission(settings.authorizationStatus))
            }
        }
    }

    private static func systemPermission(_ status: UNAuthorizationStatus) -> String {
        switch status {
        case .authorized, .provisional: return "granted"
        case .notDetermined: return "default"
        default: return "denied"
        }
    }

    private func requestPermission(for origin: String, reply: @escaping Reply) {
        guard hasInteractiveViewport(), view?.window?.isKeyWindow == true, !requestingPermission else {
            permission(for: origin) { reply($0, nil) }
            return
        }
        requestingPermission = true
        let finish: (String) -> Void = { decision in
            self.preparePermissionScript {
                self.requestingPermission = false
                reply(decision, nil)
            }
        }
        let requestSystemPermission = {
            // macOS prompts only while its application-level permission is undecided.
            UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound, .badge]) { granted, error in
                DispatchQueue.main.async {
                    finish(error != nil ? "default" : (granted ? "granted" : "denied"))
                }
            }
        }
        switch siteDecision(for: origin) {
        case "granted": requestSystemPermission()
        case "denied": finish("denied")
        default:
            channel.invokeMethod("onNotificationPermissionRequested", arguments: origin) { response in
                guard self.hasInteractiveViewport(), self.isCurrent(origin), let accepted = response as? Bool else {
                    finish("default")
                    return
                }
                self.save(accepted ? "granted" : "denied", for: origin)
                if accepted { requestSystemPermission() } else { finish("denied") }
            }
        }
    }

    private func show(_ request: [String: Any], from origin: String, reply: @escaping Reply) {
        guard let title = request["title"] as? String else {
            reply(nil, "Invalid notification title.")
            return
        }
        permission(for: origin) { [weak self] value in
            guard let self, value == "granted", self.isCurrent(origin) else {
                reply(nil, "Notifications are not allowed for this origin.")
                return
            }
            let id = Self.nextNotificationID
            Self.nextNotificationID += 1
            let arguments: [String: Any] = [
                "id": id,
                "origin": origin,
                "title": String(title.prefix(256)),
                "body": String((request["body"] as? String ?? "").prefix(2048)),
                "silent": request["silent"] as? Bool == true
            ]
            self.channel.invokeMethod("onNotification", arguments: arguments) { result in
                guard result as? Bool == true else {
                    reply(nil, "Could not display the notification.")
                    return
                }
                if self.notificationOrigins.count >= 256, let oldest = self.notificationOrigins.keys.min() {
                    self.notificationOrigins.removeValue(forKey: oldest)
                }
                self.notificationOrigins[id] = origin
                reply(id, nil)
            }
        }
    }

    private static func script(seed: String) -> String {
        #"""
        ((permissions) => {
          if (!window.isSecureContext) return;
          const handler = window.webkit.messageHandlers.WebviewPlusNotifications;
          const send = handler.postMessage.bind(handler);
          // Use the effective saved decision before the site's first script.
          let permission = permissions[location.origin] ?? 'default';
          let pending;
          let lastGesture = -Infinity;
          const tags = new Map();
          const notifications = new Map();
          const permissionStatus = new EventTarget();
          Object.defineProperty(permissionStatus, 'state', {
            get: () => permission === 'default' ? 'prompt' : permission,
          });
          const update = (decision) => {
            if (permission !== decision) {
              permission = decision;
              permissionStatus.dispatchEvent(new Event('change'));
            }
            return permission;
          };
          const refresh = () => send({action: 'status'}).then(
            (decision) => { if (!pending) update(decision); }, () => {},
          );
          addEventListener('focus', refresh);
          for (const type of ['pointerdown', 'keydown', 'click']) {
            addEventListener(type, (event) => {
              if (event.isTrusted) lastGesture = performance.now();
            }, true);
          }

          class Notification extends EventTarget {
            #shown;
            #closed = false;
            constructor(title, options = {}) {
              super();
              if (!arguments.length) throw new TypeError('Notification requires a title');
              this.title = String(title);
              this.body = String(options.body ?? '');
              this.tag = String(options.tag ?? '');
              this.data = options.data ?? null;
              this.silent = options.silent ?? null;
              if (this.tag) {
                tags.get(this.tag)?.close();
                if (tags.size >= 256) tags.delete(tags.keys().next().value);
                tags.set(this.tag, this);
              }
              this.#shown = send({action: 'show', title: this.title, body: this.body, silent: this.silent});
              this.#shown.then((id) => {
                if (this.#closed) return;
                if (notifications.size >= 256) notifications.delete(notifications.keys().next().value);
                notifications.set(id, () => this.#emit('click'));
                this.#emit('show');
              }, () => {
                this.#forgetTag();
                if (!this.#closed) this.#emit('error');
              });
            }
            static get permission() { return permission; }
            static requestPermission(callback) {
              const activated = navigator.userActivation?.isActive ?? (performance.now() - lastGesture < 1000);
              if (!pending && activated) {
                pending = send({action: 'request'}).then(update, () => permission)
                  .finally(() => { pending = undefined; });
              }
              const result = pending ?? Promise.resolve(permission);
              if (typeof callback === 'function') result.then(callback);
              return result;
            }
            close() {
              if (this.#closed) return;
              this.#closed = true;
              this.#forgetTag();
              this.#shown.then((id) => {
                notifications.delete(id);
                return send({action: 'close', id});
              }).then(
                (closed) => { if (closed) this.#emit('close'); }, () => {},
              );
            }
            #forgetTag() {
              if (this.tag && tags.get(this.tag) === this) tags.delete(this.tag);
            }
            #emit(type) {
              const event = new Event(type);
              this.dispatchEvent(event);
              if (typeof this['on' + type] === 'function') this['on' + type](event);
            }
          }
          Object.defineProperty(window, 'webviewPlusDispatchNotificationClick', {
            value(id) {
              const click = notifications.get(id);
              notifications.delete(id);
              click?.();
            },
          });
          Object.defineProperty(window, 'Notification', {value: Notification, writable: true, configurable: true});
          if (navigator.permissions?.query) {
            const query = navigator.permissions.query.bind(navigator.permissions);
            navigator.permissions.query = (descriptor) => descriptor?.name === 'notifications'
              ? refresh().then(() => permissionStatus) : query(descriptor);
          }
          refresh();
        })(\#(seed));
        """#
    }
}
