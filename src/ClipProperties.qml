import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Window

// The selected clip's speed, sound, fades and size, position and rotation.
// Each change is one undo step and is stored the way Shotcut stores it.
Pane {
    id: panel
    property int track: -1
    property int clip: -1
    property var props: ({})
    readonly property bool hasClip: props.clip !== undefined
    readonly property var clipTransform: props.transform || ({})
    readonly property bool hasTransform: clipTransform.width !== undefined

    padding: 0
    Material.background: "#121215"

    function refresh() {
        props = track >= 0 && clip >= 0 ? project.clipProperties(track, clip) : ({})
    }
    onTrackChanged: refresh()
    onClipChanged: refresh()
    Connections {
        target: project
        function onTimelineChanged() { panel.refresh() }
    }

    // Give the keyboard back to the timeline once a value is entered, so
    // Space plays again.
    function done() { Window.window.contentItem.forceActiveFocus() }
    function seconds(frames) { return (frames / project.fps).toLocaleString(Qt.locale(), 'f', 2) }
    function frames(text) {
        const value = Number.fromLocaleString(Qt.locale(), text)
        return isNaN(value) ? -1 : Math.max(0, Math.round(value * project.fps))
    }
    function number(text) { return Number.fromLocaleString(Qt.locale(), text) }

    // Size, position and rotation presets. Shotcut's affine filter fits the
    // picture inside the rectangle, keeping its shape, then turns the
    // rectangle about its center.
    function mediaAspect() {
        return props.mediaWidth > 0 && props.mediaHeight > 0 ? props.mediaWidth / props.mediaHeight
                                                             : project.width / project.height
    }
    function applyRect(x, y, w, h, rotation) {
        project.setClipTransform(track, clip, x, y, w, h, rotation)
        done()
    }
    function fitOrFill(cover) {
        const W = project.width, H = project.height
        const rotation = hasTransform ? clipTransform.rotation : 0
        const quarter = Math.abs(Math.round(rotation / 90)) % 2 === 1
        const bw = quarter ? H : W, bh = quarter ? W : H
        let w = bw, h = bh
        if (cover) {
            const a = mediaAspect()
            if (a > bw / bh) { h = bh; w = bh * a } else { w = bw; h = bw / a }
        }
        applyRect(W / 2 - w / 2, H / 2 - h / 2, w, h, rotation)
    }
    function rotate(by) {
        const W = project.width, H = project.height
        const r = hasTransform ? clipTransform : { x: 0, y: 0, width: W, height: H, rotation: 0 }
        const cx = r.x + r.width / 2, cy = r.y + r.height / 2
        let rotation = r.rotation + by
        if (rotation > 180) rotation -= 360
        if (rotation <= -180) rotation += 360
        // A quarter turn swaps the rectangle's sides around its center.
        applyRect(cx - r.height / 2, cy - r.width / 2, r.height, r.width, rotation)
    }

    component Section: Label {
        font.bold: true
        font.pixelSize: 13
        color: theme.accent
        Layout.topMargin: 14
    }
    component Field: TextField {
        Layout.preferredWidth: 76
        implicitHeight: 34
        topPadding: 6
        bottomPadding: 6
        Material.containerStyle: Material.Outlined
        horizontalAlignment: Text.AlignRight
        selectByMouse: true
        font.pixelSize: 13
        onAccepted: panel.done()
    }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: parent.width
            spacing: 6

            Item { Layout.preferredHeight: 4 }

            Label {
                visible: !panel.hasClip
                text: qsTr("Select a clip to see its properties.")
                color: "#8c8c95"
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Layout.margins: 14
            }

            ColumnLayout {
                visible: panel.hasClip
                Layout.fillWidth: true
                Layout.leftMargin: 14
                Layout.rightMargin: 14
                spacing: 6

                Label {
                    text: panel.props.name || ""
                    font.bold: true
                    font.pixelSize: 15
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                Label {
                    text: panel.props.resource || ""
                    color: "#8c8c95"
                    font.pixelSize: 11
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                Label {
                    text: qsTr("Duration %1 · starts at %2 of the file")
                          .arg(project.timecode(panel.props.length || 0))
                          .arg(project.timecode(Math.round((panel.props.in || 0) * (panel.props.speed || 1))))
                    color: "#b9b9c2"
                    font.pixelSize: 12
                }

                // Speed.
                Section { text: qsTr("Speed") }
                RowLayout {
                    enabled: !!panel.props.canChangeSpeed
                    Field {
                        id: speedField
                        objectName: "speedField"
                        text: (panel.props.speed || 1).toLocaleString(Qt.locale(), 'f', 3).replace(/0+$/, "").replace(/[.,]$/, "")
                        validator: DoubleValidator { bottom: 0.05; top: 20; locale: Qt.locale().name }
                        onEditingFinished: {
                            const value = panel.number(text)
                            if (!isNaN(value) && value > 0)
                                project.setClipSpeed(panel.track, panel.clip, value, pitch.checked)
                        }
                    }
                    Label { text: "×" }
                    CheckBox {
                        id: pitch
                        text: qsTr("Keep pitch")
                        focusPolicy: Qt.NoFocus
                        checked: !!panel.props.keepPitch
                        onClicked: project.setClipSpeed(panel.track, panel.clip, panel.props.speed || 1, checked)
                    }
                }
                Flow {
                    enabled: !!panel.props.canChangeSpeed
                    Layout.fillWidth: true
                    spacing: 4
                    Repeater {
                        model: [0.5, 0.75, 0.8, 1, 1.25, 1.5, 2]
                        delegate: Button {
                            required property real modelData
                            text: modelData.toLocaleString(Qt.locale(), 'f', modelData * 100 % 10 ? 2 : (modelData % 1 ? 1 : 0)) + "×"
                            readonly property bool current: Math.abs((panel.props.speed || 1) - modelData) < 0.0001
                            flat: true
                            Material.foreground: current ? theme.accentForeground : "#e4e4e8"
                            background: Rectangle {
                                radius: Math.min(4, theme.radius)
                                color: parent.current ? theme.accent : parent.hovered ? "#24242a" : "transparent"
                            }
                            focusPolicy: Qt.NoFocus
                            implicitHeight: 34
                            leftPadding: 8
                            rightPadding: 8
                            onClicked: project.setClipSpeed(panel.track, panel.clip, modelData, pitch.checked)
                        }
                    }
                }
                Label {
                    visible: !panel.props.canChangeSpeed
                    text: qsTr("Speed works on video and audio files.")
                    color: "#8c8c95"
                    font.pixelSize: 12
                }

                // Sound.
                Section {
                    text: qsTr("Audio")
                    visible: !!panel.props.hasAudio
                }
                RowLayout {
                    visible: !!panel.props.hasAudio
                    Label { text: qsTr("Gain"); Layout.preferredWidth: 70 }
                    Slider {
                        id: gain
                        focusPolicy: Qt.NoFocus
                        from: -30
                        to: 12
                        stepSize: 0.5
                        value: panel.props.gain || 0
                        Layout.fillWidth: true
                        onPressedChanged: if (!pressed) project.setClipGain(panel.track, panel.clip, value)
                    }
                    Label {
                        text: qsTr("%1 dB").arg(gain.value.toLocaleString(Qt.locale(), 'f', 1))
                        Layout.preferredWidth: 60
                        horizontalAlignment: Text.AlignRight
                    }
                }
                GridLayout {
                    visible: !!panel.props.hasAudio
                    columns: 4
                    columnSpacing: 8
                    Label { text: qsTr("Fade in") }
                    Field {
                        text: panel.seconds(panel.props.audioIn || 0)
                        onEditingFinished: { const f = panel.frames(text); if (f >= 0) project.setClipFade(panel.track, panel.clip, "audioIn", f) }
                    }
                    Label { text: qsTr("Fade out") }
                    Field {
                        text: panel.seconds(panel.props.audioOut || 0)
                        onEditingFinished: { const f = panel.frames(text); if (f >= 0) project.setClipFade(panel.track, panel.clip, "audioOut", f) }
                    }
                }

                // Picture.
                Section {
                    text: qsTr("Video")
                    visible: !!panel.props.hasVideo
                }
                GridLayout {
                    visible: !!panel.props.hasVideo
                    columns: 4
                    columnSpacing: 8
                    Label { text: qsTr("Fade in") }
                    Field {
                        objectName: "videoFadeIn"
                        text: panel.seconds(panel.props.videoIn || 0)
                        onEditingFinished: { const f = panel.frames(text); if (f >= 0) project.setClipFade(panel.track, panel.clip, "videoIn", f) }
                    }
                    Label { text: qsTr("Fade out") }
                    Field {
                        text: panel.seconds(panel.props.videoOut || 0)
                        onEditingFinished: { const f = panel.frames(text); if (f >= 0) project.setClipFade(panel.track, panel.clip, "videoOut", f) }
                    }
                }
                Label {
                    visible: !!panel.props.hasVideo
                    text: qsTr("Fades are in seconds; 0 removes one.")
                    color: "#8c8c95"
                    font.pixelSize: 11
                }

                Section {
                    text: qsTr("Size, position & rotation")
                    visible: !!panel.props.hasVideo
                }
                Flow {
                    visible: !!panel.props.hasVideo
                    Layout.fillWidth: true
                    spacing: 4
                    Button { text: qsTr("Fit"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.fitOrFill(false) }
                    Button { text: qsTr("Fill"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.fitOrFill(true) }
                    Button { text: qsTr("⟲ 90°"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.rotate(-90) }
                    Button { text: qsTr("⟳ 90°"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.rotate(90) }
                    Button {
                        text: qsTr("Reset")
                        flat: true
                        focusPolicy: Qt.NoFocus
                        enabled: panel.hasTransform
                        onClicked: project.clearClipTransform(panel.track, panel.clip)
                    }
                }
                GridLayout {
                    id: rectGrid
                    visible: !!panel.props.hasVideo
                    columns: 4
                    columnSpacing: 8
                    readonly property var r: panel.hasTransform ? panel.clipTransform
                                                                : { x: 0, y: 0, width: project.width, height: project.height, rotation: 0 }
                    function apply(key, text) {
                        const value = panel.number(text)
                        if (isNaN(value))
                            return
                        const r = Object.assign({}, rectGrid.r)
                        r[key] = value
                        project.setClipTransform(panel.track, panel.clip, r.x, r.y, r.width, r.height, r.rotation)
                    }
                    Label { text: "X" }
                    Field { text: Math.round(parent.r.x); onEditingFinished: parent.apply("x", text) }
                    Label { text: "Y" }
                    Field { text: Math.round(parent.r.y); onEditingFinished: parent.apply("y", text) }
                    Label { text: qsTr("Width") }
                    Field { text: Math.round(parent.r.width); onEditingFinished: parent.apply("width", text) }
                    Label { text: qsTr("Height") }
                    Field { text: Math.round(parent.r.height); onEditingFinished: parent.apply("height", text) }
                    Label { text: qsTr("Rotation") }
                    Field { text: parent.r.rotation.toLocaleString(Qt.locale(), 'f', 1); onEditingFinished: parent.apply("rotation", text) }
                    Label { text: "°" }
                }
                Label {
                    visible: !!panel.clipTransform.animated
                    text: qsTr("This clip's position is animated in Shotcut; editing here replaces the animation.")
                    color: "#e0b050"
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                Item { Layout.preferredHeight: 14 }
            }
        }
    }
}
