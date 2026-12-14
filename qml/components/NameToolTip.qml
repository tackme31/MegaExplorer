import QtQuick
// Must be imported before any other QtQuick.Controls import (compile-time
// style selection), same rule as Main.qml.
import QtQuick.Controls.FluentWinUI3
import QtQuick.Effects

// The hover name tip of both file views, drawn the way FluentWinUI3's ToolTip is
// but as a plain item: a ToolTip is a Popup, and a Popup swallows the press it
// sits under, so a tip covering the next row or the tile's thumbnail blocked
// clicks and drags there.
Item {
    id: root

    required property Item target
    property string text
    property int delay: 1000

    readonly property int gap: 4
    readonly property int edgeMargin: 4

    property bool shown: false

    parent: Overlay.overlay
    // Must not intercept anything: the point is that input reaches what is under it.
    enabled: false
    z: 1
    visible: root.shown && root.target.visible
    width: frame.width
    height: frame.height

    function place() {
        if (!root.parent)
            return;
        const p = root.target.mapToItem(root.parent, 0, 0);
        const maxX = root.parent.width - root.width - root.edgeMargin;
        root.x = Math.max(root.edgeMargin,
                          Math.min(p.x + (root.target.width - root.width) / 2, maxX));
        const above = p.y - root.height - root.gap;
        root.y = above >= root.edgeMargin ? above : p.y + root.target.height + root.gap;
    }

    Timer {
        interval: root.delay
        running: true
        onTriggered: {
            root.place();
            root.shown = true;
        }
    }

    // Never opened: only here so the colours and font come from the style's
    // ToolTip palette, which a plain Item does not inherit (it gets the system one).
    ToolTip {
        id: styleSource
    }

    MultiEffect {
        anchors.fill: frame
        source: frame
        shadowEnabled: true
        shadowOpacity: Application.styleHints.colorScheme === Qt.Light ? 0.14 : 0.26
        shadowColor: styleSource.palette.shadow
        shadowHorizontalOffset: 0
        shadowVerticalOffset: 4
        blurMax: 32
    }

    Rectangle {
        id: frame
        readonly property int padding: 8
        readonly property real maxTextWidth: root.parent
                                             ? root.parent.width - 2 * (root.edgeMargin + padding)
                                             : label.implicitWidth
        width: label.width + 2 * padding
        height: label.height + 2 * padding
        radius: 4
        color: styleSource.palette.toolTipBase
        border.width: 1
        border.color: Application.styleHints.colorScheme === Qt.Light
                      ? styleSource.palette.midlight
                      : Qt.rgba(styleSource.palette.shadow.r, styleSource.palette.shadow.g,
                                styleSource.palette.shadow.b, 0.2)

        Text {
            id: label
            x: frame.padding
            y: frame.padding
            width: Math.min(implicitWidth, frame.maxTextWidth)
            wrapMode: Text.Wrap
            text: root.text
            font: styleSource.font
            color: styleSource.palette.toolTipText
        }
    }
}
