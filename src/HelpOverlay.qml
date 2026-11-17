import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Every shortcut, shown with ? and dismissed with ?, Esc, or a click.
Rectangle {
    id: overlay
    signal dismissed()
    color: "#d0000000"

    readonly property var groups: [
        { title: qsTr("Playback"), keys: [
            ["Space", qsTr("Play or pause")],
            ["J / K / L", qsTr("Play backward, pause, play forward (press again for faster)")],
            ["← / →", qsTr("Step one frame")],
            ["Shift+← / →", qsTr("Step one second")],
            ["↑ / ↓", qsTr("Previous or next edit point")],
            ["Home / End", qsTr("Start or end of the timeline")],
            ["P", qsTr("Pop the preview out to its own window, or dock it")],
            ["F", qsTr("Fullscreen the popped-out preview")] ] },
        { title: qsTr("Editing"), keys: [
            ["S", qsTr("Split at the playhead")],
            ["Delete", qsTr("Remove the clip, leaving a gap")],
            ["X / Shift+Delete", qsTr("Remove the clip and close the gap")],
            ["Ctrl+Z / Ctrl+Shift+Z", qsTr("Undo or redo")],
            ["A", qsTr("Add media to the end of the track")],
            ["T / Shift+T", qsTr("Add a video or audio track")],
            ["H / M", qsTr("Hide or mute the track")] ] },
        { title: qsTr("Timeline"), keys: [
            ["+ / −", qsTr("Zoom in or out")],
            ["0", qsTr("Fit the timeline to the window")],
            ["Ctrl+Wheel", qsTr("Zoom at the pointer")],
            [qsTr("Drag"), qsTr("Move a clip, or trim it by its edges")],
            [qsTr("Drag the top bar"), qsTr("Move the window, like a title bar")],
            [qsTr("Right-click"), qsTr("Add or remove tracks, split or remove clips")],
            [qsTr("Drag a track name"), qsTr("Reorder tracks; higher video tracks draw on top")],
            [qsTr("Drop files"), qsTr("On the preview: a new track at the playhead. On the timeline: right there")] ] },
        { title: qsTr("Project"), keys: [
            ["Ctrl+O", qsTr("Open a project or media")],
            ["Ctrl+S / Ctrl+Shift+S", qsTr("Save or save as")],
            ["E", qsTr("Export a video")],
            ["?", qsTr("Show or hide these shortcuts")],
            ["Q", qsTr("Quit")] ] }
    ]

    MouseArea {
        anchors.fill: parent
        onClicked: overlay.dismissed()
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 880)
        height: Math.min(parent.height - 32, content.implicitHeight + 48)
        color: "#16161a"
        border.color: "#2a2a30"
        radius: theme.radius

        Flickable {
            anchors.fill: parent
            anchors.margins: 24
            contentHeight: content.implicitHeight
            clip: true

            GridLayout {
                id: content
                width: parent.width
                columns: width > 640 ? 2 : 1
                columnSpacing: 32
                rowSpacing: 20

                Repeater {
                    model: overlay.groups
                    delegate: ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        spacing: 6
                        Label {
                            text: modelData.title
                            font.bold: true
                            font.pixelSize: 14
                            color: theme.accent
                        }
                        Repeater {
                            model: modelData.keys
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 12
                                Label {
                                    text: modelData[0]
                                    font.family: "monospace"
                                    font.pixelSize: 12
                                    color: "#e4e4e8"
                                    Layout.preferredWidth: 170
                                }
                                Label {
                                    text: modelData[1]
                                    font.pixelSize: 13
                                    color: "#b9b9c2"
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
