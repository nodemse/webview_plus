import Cocoa
import FlutterMacOS

/// Factory enregistrée sous l'identifiant `plugins.noam.me/webview_plus`,
/// instanciée par Flutter à chaque `AppKitView(viewType: ...)` créé côté
/// Dart (voir `webview_plus_widget.dart`).
///
/// ⚠️ Contrairement à iOS, l'API macOS (`FlutterPlatformViewFactory`) ne
/// renvoie pas un objet `FlutterPlatformView` intermédiaire mais directement
/// la `NSView` à afficher (voir `FlutterPlatformViews.h` du SDK macOS).
/// `WebviewPlusPlatformView` est donc directement une sous-classe de
/// `WKWebview`.
class WebviewPlusFactory: NSObject, FlutterPlatformViewFactory {
    private let registrar: FlutterPluginRegistrar
    private var sessions: [Int64: WebviewPlusPlatformView] = [:]
    private let parkingView = WebviewPlusParkingView(frame: .zero)

    init(registrar: FlutterPluginRegistrar) {
        self.registrar = registrar
        super.init()
    }

    func create(withViewIdentifier viewId: Int64, arguments args: Any?) -> NSView {
        let creationParams = args as? [String: Any?]
        if let identifier = creationParams?["macOSSessionId"] as? NSNumber {
            guard let browser = sessions[identifier.int64Value] else { return NSView() }
            return WebviewPlusSessionViewport(browser: browser) { [weak self] in self?.park($0) }
        }
        return WebviewPlusPlatformView(
            viewId: viewId,
            registrar: registrar,
            creationParams: creationParams
        )
    }

    func startSession(_ id: Int64, parameters: [String: Any?]) {
        guard sessions[id] == nil else { return }
        sessions[id] = WebviewPlusPlatformView(
            viewId: id, registrar: registrar, creationParams: parameters,
            beforeInitialLoad: { [weak self] in self?.park($0) }
        )
    }

    private func park(_ browser: WebviewPlusPlatformView) {
        browser.hasSessionViewport = false
        let host = registrar.view
        if let responder = browser.window?.firstResponder as? NSView,
           responder === browser || responder.isDescendant(of: browser) {
            browser.window?.makeFirstResponder(host)
        }
        browser.removeFromSuperview()
        guard let host else { return }
        if parkingView.superview !== host {
            host.addSubview(parkingView, positioned: .below, relativeTo: nil)
        }
        // Keep WebKit attached to Flutter's window while clipping its output.
        browser.frame = NSRect(x: 0, y: 0, width: max(800, host.bounds.width),
                               height: max(510, host.bounds.height))
        parkingView.addSubview(browser)
    }

    func closeSession(_ id: Int64) {
        sessions.removeValue(forKey: id)?.closeSession()
    }

    /// Les `creationParams` sont envoyés depuis Dart via `StandardMessageCodec`
    /// (voir `creationParamsCodec` dans `AppKitView`) : on doit utiliser le
    /// même codec ici pour pouvoir les décoder correctement.
    func createArgsCodec() -> (FlutterMessageCodec & NSObjectProtocol)? {
        FlutterStandardMessageCodec.sharedInstance()
    }
}

private final class WebviewPlusParkingView: NSView {
    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer?.masksToBounds = true
        setAccessibilityHidden(true)
    }

    required init?(coder: NSCoder) { return nil }
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}

private final class WebviewPlusSessionViewport: NSView {
    private weak var browser: WebviewPlusPlatformView?
    private let park: (WebviewPlusPlatformView) -> Void

    init(browser: WebviewPlusPlatformView, park: @escaping (WebviewPlusPlatformView) -> Void) {
        self.browser = browser
        self.park = park
        super.init(frame: .zero)
    }

    required init?(coder: NSCoder) { return nil }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        guard let browser else { return }
        if window == nil {
            if browser.superview === self { park(browser) }
        } else if browser.superview !== self {
            browser.hasSessionViewport = true
            browser.removeFromSuperview()
            browser.frame = bounds
            addSubview(browser)
        }
    }
}
