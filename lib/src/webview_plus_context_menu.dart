import 'dart:async';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/widgets.dart';

/// Callback exécuté quand l'utilisateur appuie sur un [ContextMenuItem]
/// personnalisé. [selectedText] contient le texte actuellement sélectionné
/// dans la page (chaîne vide si aucune sélection, par ex. menu déclenché sur
/// une image ou un lien).
typedef ContextMenuAction = FutureOr<void> Function(String selectedText);

/// Élément personnalisé ajouté au menu contextuel natif (menu affiché lors
/// d'une sélection de texte ou d'un appui long / clic droit).
///
/// Disponible sur **Android, iOS, macOS, Windows et Linux** :
///
/// | Plateforme | Où apparaît l'élément | Icône |
/// |---|---|---|
/// | Android | `ActionMode` de sélection de texte | oui (là où l'OS l'affiche) |
/// | iOS | menu long-press (`UIContextMenuConfiguration`) | oui |
/// | macOS | `NSMenu` du clic droit | oui |
/// | Windows | menu WebView2 (clic droit) | oui |
/// | Linux | menu WebKitGTK (clic droit) | non (limite de WebKitGTK) |
///
/// Sur le **Web**, un `iframe` ne permet pas d'étendre le menu du navigateur :
/// la liste est ignorée.
class ContextMenuItem {
  const ContextMenuItem({
    required this.id,
    required this.name,
    required this.action,
    this.icon,
  });

  /// Identifiant unique de l'élément, renvoyé par le natif lorsqu'il est
  /// sélectionné afin de retrouver le bon [action].
  final String id;

  /// Libellé affiché dans le menu.
  final String name;

  /// Callback exécuté à la sélection de cet élément.
  final ContextMenuAction action;

  /// Icône optionnelle de l'élément : octets d'une image **PNG**.
  ///
  /// Pour partir d'un `IconData` (ex. `Icons.translate`), utiliser
  /// [ContextMenuItem.renderIcon].
  final Uint8List? icon;

  Map<String, dynamic> toMap() => <String, dynamic>{
        'id': id,
        'name': name,
        if (icon != null) 'icon': icon,
      };

  /// Dessine un [IconData] en PNG (carré de [size] pixels logiques, multiplié
  /// par [pixelRatio]) utilisable comme [icon].
  ///
  /// Les menus natifs ne suivent pas le thème Flutter : la [color] doit donc
  /// contraster avec le fond du menu (sombre par défaut ; passer une couleur
  /// claire pour un menu sombre).
  static Future<Uint8List> renderIcon(
    IconData icon, {
    double size = 18,
    double pixelRatio = 2,
    Color color = const Color(0xFF424242),
  }) async {
    final double px = size * pixelRatio;
    final ui.PictureRecorder recorder = ui.PictureRecorder();
    final Canvas canvas = Canvas(recorder);
    final TextPainter painter = TextPainter(textDirection: TextDirection.ltr)
      ..text = TextSpan(
        text: String.fromCharCode(icon.codePoint),
        style: TextStyle(
          fontSize: px,
          fontFamily: icon.fontFamily,
          package: icon.fontPackage,
          color: color,
        ),
      )
      ..layout();
    painter.paint(
      canvas,
      Offset((px - painter.width) / 2, (px - painter.height) / 2),
    );
    final ui.Image image =
        await recorder.endRecording().toImage(px.ceil(), px.ceil());
    final ByteData? data =
        await image.toByteData(format: ui.ImageByteFormat.png);
    image.dispose();
    return data!.buffer.asUint8List();
  }
}

/// Éléments par défaut du menu contextuel natif (sélection de texte),
/// individuellement désactivables via
/// `WebviewSettings.disabledDefaultContextMenuItems`.
///
/// Chaque plateforme gère elle-même la correspondance : Android retire
/// l'entrée `android.R.id.*` correspondante de l'`ActionMode`, iOS bloque
/// l'action via `canPerformAction(_:withSender:)`, Windows / Linux / macOS
/// retirent l'entrée équivalente du menu du clic droit.
enum DefaultContextMenuItem {
  copy,
  cut,
  paste,
  selectAll,
}
