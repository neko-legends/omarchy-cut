import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Window
import OmarchyCut

// The preview in a window of its own, to put on another monitor. It is a
// top-level window rather than a dialog of the editor, so Hyprland tiles
// and moves it like any other; dragging the picture moves the window, and
// double-clicking or F makes it fullscreen.
Window {
    id: preview
    signal dock()

    title: qsTr("%1 preview — Omarchy Cut").arg(project.title)
    color: "#000000"
    width: 960
    height: Math.round(960 / Math.max(0.3, project.displayAspect))
    minimumWidth: 200
    minimumHeight: 120
    transientParent: null

    Material.theme: Material.Dark
    Material.accent: theme.accent

    function toggleFullScreen() {
        visibility = visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
    }

    onClosing: preview.dock()

    VideoOutput {
        anchors.fill: parent
        source: player
        aspect: project.displayAspect
    }

    // Moving the window from anywhere on the picture.
    DragHandler {
        target: null
        onActiveChanged: if (active) preview.startSystemMove()
    }
    TapHandler {
        onDoubleTapped: preview.toggleFullScreen()
    }
    HoverHandler { id: hover }

    // Time and a hint, only while the pointer is over the window.
    Rectangle {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 12
        width: hint.implicitWidth + 20
        height: hint.implicitHeight + 12
        radius: Math.min(6, theme.radius)
        color: "#b0000000"
        opacity: hover.hovered ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 150 } }
        Label {
            id: hint
            anchors.centerIn: parent
            text: project.timecode(player.position) + "   " + qsTr("F fullscreen · P dock")
            font.pixelSize: 12
            color: "#e4e4e8"
        }
    }

    Shortcut { sequence: "F"; onActivated: preview.toggleFullScreen() }
    Shortcut {
        sequence: "Esc"
        enabled: preview.visibility === Window.FullScreen
        onActivated: preview.visibility = Window.Windowed
    }
}
