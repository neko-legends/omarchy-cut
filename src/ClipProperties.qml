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

    // The rectangle shown and edited: the one being dragged, else the
    // clip's, else the media fitted to the canvas at 0 degrees.
    property var liveRect: null
    property var dragStart: null
    readonly property var rect: liveRect ? liveRect
                                         : hasTransform ? clipTransform
                                                        : fitBox(0, false)
    // About one project pixel per screen pixel on a 1080-wide frame, more on bigger ones.
    readonly property real pixelStep: Math.max(1, project.width / 1080)

    function scalePercent(r) {
        const fit = fitBox(r.rotation, false)
        return fit.width > 0 ? 100 * r.width / fit.width : 100
    }
    function scaleAround(r, from, factor) {
        r.width = Math.max(1, from.width * factor)
        r.height = Math.max(1, from.height * factor)
        r.x = from.x + from.width / 2 - r.width / 2
        r.y = from.y + from.height / 2 - r.height / 2
    }
    // Shows the selected clip while it is being changed.
    function ensurePlayheadInClip() {
        for (const t of project.tracks) {
            if (t.index !== track)
                continue
            for (const c of t.clips)
                if (c.index === clip && (player.position < c.start || player.position >= c.start + c.length))
                    player.seek(c.start)
        }
    }
    function beginDrag() {
        if (!hasClip)
            return
        ensurePlayheadInClip()
        dragStart = Object.assign({}, rect)
        project.beginLiveEdit()
    }
    function dragTo(r) {
        if (!dragStart)
            return
        liveRect = r
        project.liveClipTransform(track, clip, r.x, r.y, r.width, r.height, r.rotation)
    }
    function scrubTo(key, delta) {
        if (!dragStart)
            return
        const r = Object.assign({}, dragStart)
        if (key === "scale")
            scaleAround(r, dragStart, Math.max(0.02, 1 + delta / 100))
        else if (key === "width" || key === "height")
            r[key] = Math.max(1, dragStart[key] + delta)
        else
            r[key] = dragStart[key] + delta
        dragTo(r)
    }
    function moveBy(dx, dy) {
        if (!dragStart)
            return
        dragTo(Object.assign({}, dragStart, { x: dragStart.x + dx, y: dragStart.y + dy }))
    }
    function endDrag() {
        if (!dragStart)
            return
        dragStart = null
        project.endLiveEdit()
        liveRect = null
    }

    // A name that changes its value when dragged sideways.
    component ScrubLabel: Label {
        id: scrub
        property var panelRef
        property string key
        property real step: 1
        color: area.pressed || area.containsMouse ? theme.accent : "#e4e4e8"
        font.underline: area.containsMouse
        MouseArea {
            id: area
            anchors.fill: parent
            anchors.margins: -6
            hoverEnabled: true
            preventStealing: true
            cursorShape: Qt.SizeHorCursor
            property real startX: 0
            onPressed: mouse => {
                startX = mapToItem(null, mouse.x, 0).x
                scrub.panelRef.beginDrag()
            }
            onPositionChanged: mouse => {
                if (!pressed)
                    return
                const dx = mapToItem(null, mouse.x, 0).x - startX
                scrub.panelRef.scrubTo(scrub.key, dx * scrub.step * (mouse.modifiers & Qt.ShiftModifier ? 0.1 : 1))
            }
            onReleased: scrub.panelRef.endDrag()
            onCanceled: scrub.panelRef.endDrag()
        }
    }

    // Size, position and rotation presets. MLT's affine filter draws the
    // unrotated media inside `rect` (preserving mediaAspect), then rotates it
    // around its center. Keeping `rect` at `mediaAspect` ensures the visual
    // picture and its selection outline always match pixel-for-pixel.
    function mediaAspect() {
        return props.mediaWidth > 0 && props.mediaHeight > 0 ? props.mediaWidth / props.mediaHeight
                                                             : project.width / Math.max(1, project.height)
    }
    function fitBox(rotation, cover) {
        const W = Math.max(1, project.width), H = Math.max(1, project.height)
        const quarter = Math.abs(Math.round(rotation / 90)) % 2 === 1
        // Available visual bounds for the unrotated media once rotated by `rotation`.
        const bw = quarter ? H : W, bh = quarter ? W : H
        const a = mediaAspect()
        let w, h
        if (cover) {
            if (a > bw / bh) { h = bh; w = bh * a } else { w = bw; h = bw / a }
        } else {
            if (a > bw / bh) { w = bw; h = bw / a } else { h = bh; w = bh * a }
        }
        return { x: W / 2 - w / 2, y: H / 2 - h / 2, width: w, height: h, rotation: rotation }
    }
    function applyRect(x, y, w, h, rotation) {
        project.setClipTransform(track, clip, x, y, w, h, rotation)
        done()
    }
    function fitOrFill(cover) {
        const rotation = hasTransform ? clipTransform.rotation : 0
        const b = fitBox(rotation, cover)
        applyRect(b.x, b.y, b.width, b.height, rotation)
    }
    function rotate(by) {
        const r = rect
        let rotation = r.rotation + by
        if (rotation > 180) rotation -= 360
        if (rotation <= -180) rotation += 360
        const prevFit = fitBox(r.rotation, false)
        const nextFit = fitBox(rotation, false)
        const relScale = hasTransform && prevFit.width > 0 ? r.width / prevFit.width : 1
        const w = nextFit.width * relScale
        const h = nextFit.height * relScale
        const cx = hasTransform ? r.x + r.width / 2 : project.width / 2
        const cy = hasTransform ? r.y + r.height / 2 : project.height / 2
        applyRect(cx - w / 2, cy - h / 2, w, h, rotation)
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
                    Button { text: qsTr("Turn left"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.rotate(-90) }
                    Button { text: qsTr("Turn right"); flat: true; focusPolicy: Qt.NoFocus; onClicked: panel.rotate(90) }
                    Button {
                        text: qsTr("Reset")
                        flat: true
                        focusPolicy: Qt.NoFocus
                        enabled: panel.hasTransform
                        onClicked: project.clearClipTransform(panel.track, panel.clip)
                    }
                }
                Label {
                    visible: !!panel.props.hasVideo
                    text: qsTr("Drag a name left or right to change it (Shift for fine steps), or drag the picture in the preview to move it.")
                    color: "#8c8c95"
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                GridLayout {
                    id: rectGrid
                    visible: !!panel.props.hasVideo
                    columns: 4
                    columnSpacing: 8
                    function apply(key, text) {
                        const value = panel.number(text)
                        if (isNaN(value))
                            return
                        const r = Object.assign({}, panel.rect)
                        if (key === "scale") {
                            const factor = Math.max(0.01, value / Math.max(1, panel.scalePercent(r)))
                            panel.scaleAround(r, r, factor)
                        } else {
                            r[key] = value
                        }
                        project.setClipTransform(panel.track, panel.clip, r.x, r.y, r.width, r.height, r.rotation)
                    }
                    ScrubLabel { panelRef: panel; key: "x"; step: panel.pixelStep; text: "X" }
                    Field { text: Math.round(panel.rect.x); onEditingFinished: rectGrid.apply("x", text) }
                    ScrubLabel { panelRef: panel; key: "y"; step: panel.pixelStep; text: "Y" }
                    Field { text: Math.round(panel.rect.y); onEditingFinished: rectGrid.apply("y", text) }
                    ScrubLabel { panelRef: panel; key: "width"; step: panel.pixelStep; text: qsTr("Width") }
                    Field { text: Math.round(panel.rect.width); onEditingFinished: rectGrid.apply("width", text) }
                    ScrubLabel { panelRef: panel; key: "height"; step: panel.pixelStep; text: qsTr("Height") }
                    Field { text: Math.round(panel.rect.height); onEditingFinished: rectGrid.apply("height", text) }
                    ScrubLabel { panelRef: panel; key: "scale"; step: 0.5; text: qsTr("Scale") }
                    Field {
                        text: Math.round(panel.scalePercent(panel.rect)) + "%"
                        onEditingFinished: rectGrid.apply("scale", text.replace("%", ""))
                    }
                    ScrubLabel { panelRef: panel; key: "rotation"; step: 0.5; text: qsTr("Rotation") }
                    Field {
                        text: panel.rect.rotation.toLocaleString(Qt.locale(), 'f', 1) + "°"
                        onEditingFinished: rectGrid.apply("rotation", text.replace("°", ""))
                    }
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
