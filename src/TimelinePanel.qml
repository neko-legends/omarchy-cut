import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Shapes
import OmarchyCut

// The multitrack timeline: a ruler to scrub on, one row per track, and the
// playhead. Clips move by dragging and trim by dragging their edges; every
// change goes through the project, so it is one undo step and the preview
// redraws.
Item {
    id: timeline

    property int selectedTrack: -1
    property int selectedClip: -1
    property real framePixels: 1
    property bool fitted: true
    readonly property int headerWidth: 136
    readonly property int rulerHeight: 26
    readonly property int videoRowHeight: 76
    readonly property int audioRowHeight: 60
    readonly property int length: project.length
    readonly property var tracks: project.tracks
    readonly property color accent: theme.accent

    signal emptyClicked()
    signal addMediaRequested()
    // Files dropped on the timeline: track -1 means below the last track.
    signal filesDropped(var paths, int track, int position)

    // Reordering tracks by dragging their headers.
    property int draggedRow: -1
    property int dropRow: -1
    property real dragOffset: 0

    // Right-click menu for clips, tracks and empty space. Items that do not
    // apply to what was clicked are hidden.
    // Wayland does not tell apps where the pointer is on screen, so the
    // menu opens at the click's position within the item clicked.
    function openMenu(track, clip, frame, item, x, y) {
        menu.clickedTrack = track
        menu.clickedClip = clip
        menu.clickedFrame = frame
        if (track >= 0)
            selectedTrack = track
        selectedClip = clip
        const p = item.mapToItem(timeline, x, y)
        menu.popup(timeline, p.x, p.y)
    }
    function trackData(index) {
        for (let i = 0; i < tracks.length; ++i)
            if (tracks[i].index === index)
                return tracks[i]
        return null
    }
    function clipData(track, clip) {
        const t = trackData(track)
        if (!t)
            return null
        for (let i = 0; i < t.clips.length; ++i)
            if (t.clips[i].index === clip)
                return t.clips[i]
        return null
    }

    Menu {
        id: menu
        width: 300
        background: Rectangle {
            implicitWidth: 300
            color: "#1c1c21"
            border.color: "#2e2e35"
            radius: Math.min(6, theme.radius)
        }
        property int clickedTrack: -1
        property int clickedClip: -1
        property int clickedFrame: 0
        readonly property var trackInfo: timeline.trackData(clickedTrack)
        readonly property var clipInfo: timeline.clipData(clickedTrack, clickedClip)
        readonly property bool onClip: !!clipInfo
        readonly property bool onTrack: !!trackInfo
        readonly property bool playheadInClip: onClip && player.position > clipInfo.start
                                               && player.position < clipInfo.start + clipInfo.length

        component Item_: MenuItem { height: visible ? implicitHeight : 0 }
        component Line: MenuSeparator { height: visible ? implicitHeight : 0 }

        Item_ {
            visible: menu.onClip
            enabled: menu.playheadInClip
            text: qsTr("Split at playhead")
            onTriggered: project.split(menu.clickedTrack, player.position)
        }
        Item_ {
            visible: menu.onClip
            text: qsTr("Remove clip, leaving a gap")
            onTriggered: { project.lift(menu.clickedTrack, menu.clickedClip); timeline.selectedClip = -1 }
        }
        Item_ {
            visible: menu.onClip
            text: qsTr("Remove clip and close the gap")
            onTriggered: { project.rippleDelete(menu.clickedTrack, menu.clickedClip); timeline.selectedClip = -1 }
        }
        Line { visible: menu.onClip }
        Item_ {
            visible: menu.onTrack && !menu.trackInfo?.audio
            text: menu.onTrack && menu.trackInfo?.hidden ? qsTr("Show track") : qsTr("Hide track")
            onTriggered: project.toggleHidden(menu.clickedTrack)
        }
        Item_ {
            visible: menu.onTrack
            text: menu.onTrack && menu.trackInfo?.muted ? qsTr("Unmute track") : qsTr("Mute track")
            onTriggered: project.toggleMuted(menu.clickedTrack)
        }
        Item_ {
            visible: menu.onTrack
            text: menu.onTrack ? qsTr("Remove track %1").arg(menu.trackInfo?.name) : ""
            onTriggered: {
                project.removeTrack(menu.clickedTrack)
                timeline.selectedTrack = -1
                timeline.selectedClip = -1
            }
        }
        Line { visible: menu.onTrack }
        Item_ {
            text: qsTr("Add video track")
            enabled: project.hasTimeline
            onTriggered: { const t = project.addTrack(false); if (t >= 0) timeline.selectedTrack = t }
        }
        Item_ {
            text: qsTr("Add audio track")
            enabled: project.hasTimeline
            onTriggered: { const t = project.addTrack(true); if (t >= 0) timeline.selectedTrack = t }
        }
        Item_ {
            text: menu.onTrack ? qsTr("Add media to %1…").arg(menu.trackInfo?.name) : qsTr("Add media…")
            onTriggered: timeline.addMediaRequested()
        }
    }

    readonly property real minimumZoom: 0.005
    readonly property real maximumZoom: 40
    function setZoom(value) {
        const anchorX = Math.max(0, Math.min(flick.width, player.position * framePixels - flick.contentX))
        zoom(value / framePixels, anchorX)
    }
    function fit() {
        framePixels = Math.max(0.005, (flick.width - 48) / Math.max(1, length))
        fitted = true
        flick.contentX = 0
    }
    function zoom(factor, anchorX) {
        if (anchorX === undefined)
            anchorX = Math.max(0, player.position * framePixels - flick.contentX)
        const frame = (flick.contentX + anchorX) / framePixels
        framePixels = Math.max(0.005, Math.min(40, framePixels * factor))
        fitted = false
        flick.contentX = Math.max(0, frame * framePixels - anchorX)
    }
    function frameAt(x) { return Math.max(0, Math.round(x / framePixels)) }
    function rowHeight(track) { return track && track.audio ? audioRowHeight : videoRowHeight }
    function rowTop(row) {
        let y = rulerHeight
        for (let i = 0; i < row && i < tracks.length; ++i)
            y += rowHeight(tracks[i])
        return y
    }
    function rowAt(y) {
        let top = rulerHeight
        for (let i = 0; i < tracks.length; ++i) {
            top += rowHeight(tracks[i])
            if (y < top)
                return i
        }
        return tracks.length - 1
    }
    // Snaps a frame to the playhead or any clip edge within 8 pixels.
    function snap(frame) {
        let best = frame, distance = 8 / framePixels
        const points = project.editPoints.concat([player.position])
        for (let i = 0; i < points.length; ++i) {
            const d = Math.abs(points[i] - frame)
            if (d < distance) {
                distance = d
                best = points[i]
            }
        }
        return best
    }
    function trackName(index) {
        for (let i = 0; i < tracks.length; ++i)
            if (tracks[i].index === index)
                return tracks[i].name
        return ""
    }

    onWidthChanged: if (fitted) fit()
    onLengthChanged: if (fitted) fit()

    // Keep the playhead in view while playing, a page at a time.
    Connections {
        target: player
        function onPositionChanged() {
            if (!player.playing && !scrubber.pressed)
                return
            const x = player.position * timeline.framePixels
            if (x > flick.contentX + flick.width - 24 || x < flick.contentX)
                flick.contentX = Math.max(0, Math.min(flick.contentWidth - flick.width, x - 24))
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "#121215"
    }

    // Track headers, scrolled with the rows.
    Item {
        id: headers
        width: timeline.headerWidth
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true

        Rectangle {
            width: parent.width
            height: timeline.rulerHeight
            color: "#18181c"
            z: 2
            Label {
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 10
                text: project.timecode(player.position)
                font.family: "monospace"
                font.pixelSize: 12
                color: "#cfcfd4"
            }
        }

        Column {
            y: timeline.rulerHeight - flick.contentY
            width: parent.width
            Repeater {
                model: timeline.tracks
                delegate: Rectangle {
                    id: header
                    required property var modelData
                    required property int index
                    width: headers.width
                    height: timeline.rowHeight(modelData)
                    color: timeline.selectedTrack === modelData.index ? "#24242a" : "#18181c"
                    border.color: "#26262c"
                    z: timeline.draggedRow === index ? 2 : 1
                    opacity: timeline.draggedRow === index ? 0.75 : 1
                    transform: Translate { y: timeline.draggedRow === header.index ? timeline.dragOffset : 0 }

                    Rectangle {
                        visible: timeline.selectedTrack === modelData.index
                        width: 3
                        height: parent.height
                        color: timeline.accent
                    }
                    // Click selects the track; dragging up or down reorders it
                    // among tracks of its kind (video above, audio below).
                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        preventStealing: true
                        cursorShape: timeline.draggedRow === header.index ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                        property real pressY: 0
                        onPressed: mouse => {
                            if (mouse.button === Qt.RightButton) {
                                timeline.openMenu(modelData.index, -1, player.position, parent, mouse.x, mouse.y)
                                return
                            }
                            pressY = mapToItem(timeline, 0, mouse.y).y
                            timeline.selectedTrack = modelData.index
                            timeline.selectedClip = -1
                        }
                        onPositionChanged: mouse => {
                            if (!(pressedButtons & Qt.LeftButton))
                                return
                            const y = mapToItem(timeline, 0, mouse.y).y
                            if (timeline.draggedRow < 0 && Math.abs(y - pressY) < 6)
                                return
                            timeline.draggedRow = header.index
                            timeline.dragOffset = y - pressY
                            const row = timeline.rowAt(y + flick.contentY)
                            timeline.dropRow = row >= 0 && timeline.tracks[row].audio === modelData.audio ? row : -1
                        }
                        onReleased: {
                            const from = timeline.draggedRow, to = timeline.dropRow
                            timeline.draggedRow = -1
                            timeline.dropRow = -1
                            timeline.dragOffset = 0
                            if (from < 0 || to < 0 || from === to)
                                return
                            // The move rebuilds these headers, this one included,
                            // so finish with the timeline before making it.
                            const target = timeline.tracks[to].index
                            const moving = modelData.index
                            timeline.selectedTrack = target
                            project.moveTrack(moving, target)
                        }
                        onCanceled: { timeline.draggedRow = -1; timeline.dropRow = -1; timeline.dragOffset = 0 }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 4
                        spacing: 0
                        Label {
                            text: modelData.name
                            font.pixelSize: 13
                            font.bold: true
                            color: modelData.hidden || modelData.muted ? "#77777f" : "#e4e4e8"
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        ToolButton {
                            visible: !modelData.audio
                            focusPolicy: Qt.NoFocus
                            implicitWidth: 30
                            implicitHeight: 30
                            padding: 0
                            onClicked: project.toggleHidden(modelData.index)
                            contentItem: Icon {
                                name: modelData.hidden ? "eyeOff" : "eye"
                                color: modelData.hidden ? "#77777f" : "#cfcfd4"
                            }
                            ToolTip.visible: hovered
                            ToolTip.text: modelData.hidden ? qsTr("Show track (H)") : qsTr("Hide track (H)")
                        }
                        ToolButton {
                            focusPolicy: Qt.NoFocus
                            implicitWidth: 30
                            implicitHeight: 30
                            padding: 0
                            onClicked: project.toggleMuted(modelData.index)
                            contentItem: Icon {
                                name: modelData.muted ? "speakerOff" : "speaker"
                                color: modelData.muted ? "#77777f" : "#cfcfd4"
                            }
                            ToolTip.visible: hovered
                            ToolTip.text: modelData.muted ? qsTr("Unmute track (M)") : qsTr("Mute track (M)")
                        }
                    }
                }
            }
        }
    }

    Flickable {
        id: flick
        anchors.left: headers.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: Math.max(width, timeline.length * timeline.framePixels + width / 2)
        contentHeight: Math.max(height, timeline.rowTop(timeline.tracks.length) + 24)
        interactive: false

        ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        // Wheel scrolls through time, Ctrl+wheel zooms at the pointer, and
        // Shift+wheel scrolls between tracks.
        WheelHandler {
            acceptedModifiers: Qt.ControlModifier
            onWheel: event => timeline.zoom(event.angleDelta.y > 0 ? 1.25 : 0.8, point.position.x)
        }
        WheelHandler {
            acceptedModifiers: Qt.NoModifier
            onWheel: event => {
                const delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
                flick.contentX = Math.max(0, Math.min(flick.contentWidth - flick.width, flick.contentX - delta))
            }
        }
        WheelHandler {
            acceptedModifiers: Qt.ShiftModifier
            onWheel: event => flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, flick.contentY - event.angleDelta.y))
        }

        // Clicking empty track space moves the playhead there and picks the track.
        MouseArea {
            width: flick.contentWidth
            height: flick.contentHeight
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onPressed: mouse => {
                if (mouse.button === Qt.RightButton) {
                    // Below the last track there is no track to act on.
                    const below = mouse.y >= timeline.rowTop(timeline.tracks.length)
                    const row = timeline.rowAt(mouse.y)
                    timeline.openMenu(below || mouse.y <= timeline.rulerHeight || row < 0 ? -1 : timeline.tracks[row].index,
                                      -1, timeline.frameAt(mouse.x), flick.contentItem, mouse.x, mouse.y)
                    return
                }
                const row = timeline.rowAt(mouse.y)
                if (row >= 0 && mouse.y > timeline.rulerHeight)
                    timeline.selectedTrack = timeline.tracks[row].index
                timeline.selectedClip = -1
                player.seek(timeline.frameAt(mouse.x))
                timeline.emptyClicked()
            }
            onPositionChanged: mouse => { if (pressed && pressedButtons & Qt.LeftButton) player.seek(timeline.frameAt(mouse.x)) }
        }

        // Rows and their clips.
        Repeater {
            model: timeline.tracks
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                y: timeline.rowTop(index)
                width: flick.contentWidth
                height: timeline.rowHeight(modelData)
                z: 1

                Rectangle {
                    anchors.fill: parent
                    color: timeline.selectedTrack === row.modelData.index ? "#17171b" : "transparent"
                    border.color: "#1f1f24"
                }

                Repeater {
                    model: row.modelData.clips
                    delegate: Rectangle {
                        id: clipItem
                        required property var modelData
                        readonly property bool selected: timeline.selectedTrack === row.modelData.index
                                                         && timeline.selectedClip === modelData.index
                        // Live offsets while dragging, in frames and rows.
                        property int moveFrames: 0
                        property int moveRows: 0
                        property int trimLeft: 0
                        property int trimRight: 0

                        x: (modelData.start + moveFrames + trimLeft) * timeline.framePixels
                        y: 3 + (moveRows === 0 ? 0 : timeline.rowTop(row.index + moveRows) - timeline.rowTop(row.index))
                        z: moveFrames !== 0 || moveRows !== 0 ? 10 : 1
                        width: Math.max(2, (modelData.length - trimLeft + trimRight) * timeline.framePixels - 1)
                        height: row.height - 6
                        radius: Math.min(4, theme.radius)
                        color: row.modelData.audio ? "#1d3a30" : "#2b3550"
                        opacity: (row.modelData.hidden || row.modelData.muted) ? 0.5 : 1
                        border.width: selected ? 2 : 1
                        border.color: selected ? timeline.accent : Qt.lighter(color, 1.4)
                        clip: true

                        // The clip's sound, so cuts can land on the beat.
                        Waveform {
                            id: wave
                            visible: clipItem.modelData.hasAudio && clipItem.width > 4
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 1
                            height: row.modelData.audio ? parent.height - 22 : Math.min(34, parent.height - 24)
                            resource: clipItem.modelData.resource
                            from: (clipItem.modelData.in + clipItem.trimLeft) * clipItem.modelData.speed / project.fps
                            to: (clipItem.modelData.out + 1 + clipItem.trimRight) * clipItem.modelData.speed / project.fps
                            color: row.modelData.muted ? "#40ffffff" : (row.modelData.audio ? "#a06fe3b8" : "#a0a8b8ff")
                        }
                        // Fades, drawn as Shotcut draws them.
                        Shape {
                            id: fades
                            anchors.fill: parent
                            visible: clipItem.modelData.fadeIn > 0 || clipItem.modelData.fadeOut > 0
                            readonly property real fadeIn: Math.min(width, clipItem.modelData.fadeIn * timeline.framePixels)
                            readonly property real fadeOut: Math.min(width, clipItem.modelData.fadeOut * timeline.framePixels)
                            ShapePath {
                                strokeColor: "#90ffffff"
                                strokeWidth: 1
                                fillColor: "#55000000"
                                startX: 0; startY: 0
                                PathLine { x: fades.fadeIn; y: 0 }
                                PathLine { x: 0; y: clipItem.height }
                                PathLine { x: 0; y: 0 }
                            }
                            ShapePath {
                                strokeColor: "#90ffffff"
                                strokeWidth: 1
                                fillColor: "#55000000"
                                startX: clipItem.width; startY: 0
                                PathLine { x: clipItem.width - fades.fadeOut; y: 0 }
                                PathLine { x: clipItem.width; y: clipItem.height }
                                PathLine { x: clipItem.width; y: 0 }
                            }
                        }
                        Label {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 6
                            text: clipItem.modelData.name
                            elide: Text.ElideRight
                            font.pixelSize: 12
                            color: "#f2f2f5"
                            visible: clipItem.width > 30
                        }
                        Label {
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 6
                            text: project.timecode(clipItem.modelData.length - clipItem.trimLeft + clipItem.trimRight)
                            font.pixelSize: 10
                            font.family: "monospace"
                            color: "#b9b9c2"
                            visible: clipItem.width > 200
                        }

                        MouseArea {
                            id: body
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            preventStealing: true
                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            property real pressX: 0
                            property real pressY: 0
                            property bool dragging: false
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onPressed: mouse => {
                                dragging = mouse.button === Qt.LeftButton
                                if (!dragging) {
                                    timeline.openMenu(row.modelData.index, clipItem.modelData.index, player.position, body, mouse.x, mouse.y)
                                    return
                                }
                                timeline.selectedTrack = row.modelData.index
                                timeline.selectedClip = clipItem.modelData.index
                                const p = mapToItem(flick.contentItem, mouse.x, mouse.y)
                                pressX = p.x
                                pressY = p.y
                            }
                            onPositionChanged: mouse => {
                                if (!dragging)
                                    return
                                const p = mapToItem(flick.contentItem, mouse.x, mouse.y)
                                const start = clipItem.modelData.start
                                let frames = Math.round((p.x - pressX) / timeline.framePixels)
                                // Either edge may snap; take whichever is closer.
                                const startSnap = timeline.snap(start + frames) - start
                                const endSnap = timeline.snap(start + clipItem.modelData.length + frames) - start - clipItem.modelData.length
                                frames = Math.abs(startSnap - frames) <= Math.abs(endSnap - frames) ? startSnap : endSnap
                                clipItem.moveFrames = Math.max(-start, frames)
                                // Clips change tracks only among tracks of their kind.
                                const target = timeline.rowAt(p.y)
                                clipItem.moveRows = timeline.tracks[target].audio === row.modelData.audio ? target - row.index : 0
                            }
                            onReleased: {
                                if (!dragging)
                                    return
                                dragging = false
                                const frames = clipItem.moveFrames, rows = clipItem.moveRows
                                clipItem.moveFrames = 0
                                clipItem.moveRows = 0
                                if (frames === 0 && rows === 0)
                                    return
                                // The move rebuilds this delegate; keep what is needed
                                // in locals so nothing reaches into it afterwards.
                                const tl = timeline
                                const toTrack = tl.tracks[row.index + rows].index
                                const start = clipItem.modelData.start + frames
                                const moved = project.moveClip(row.modelData.index, clipItem.modelData.index, toTrack, start)
                                if (moved)
                                    tl.selectedTrack = toTrack
                                tl.selectedClip = moved ? project.clipAt(toTrack, start) : -1
                            }
                            onCanceled: { clipItem.moveFrames = 0; clipItem.moveRows = 0 }
                        }

                        // Trim handles on both edges.
                        Repeater {
                            model: ["left", "right"]
                            delegate: MouseArea {
                                required property string modelData
                                readonly property bool isLeft: modelData === "left"
                                width: 7
                                height: parent.height
                                x: isLeft ? 0 : parent.width - width
                                preventStealing: true
                                hoverEnabled: true
                                cursorShape: Qt.SizeHorCursor
                                property real pressX: 0
                                Rectangle {
                                    anchors.fill: parent
                                    color: timeline.accent
                                    opacity: parent.containsMouse || parent.pressed ? 0.8 : 0
                                }
                                onPressed: mouse => {
                                    timeline.selectedTrack = row.modelData.index
                                    timeline.selectedClip = clipItem.modelData.index
                                    pressX = mapToItem(flick.contentItem, mouse.x, 0).x
                                }
                                onPositionChanged: mouse => {
                                    if (!pressed)
                                        return
                                    const c = clipItem.modelData
                                    const dx = mapToItem(flick.contentItem, mouse.x, 0).x - pressX
                                    let frames = Math.round(dx / timeline.framePixels)
                                    if (isLeft) {
                                        frames = timeline.snap(c.start + frames) - c.start
                                        clipItem.trimLeft = Math.max(-c.in, Math.min(c.length - 1, frames))
                                    } else {
                                        frames = timeline.snap(c.start + c.length + frames) - c.start - c.length
                                        clipItem.trimRight = Math.max(1 - c.length, Math.min(c.mediaLength - 1 - c.out, frames))
                                    }
                                }
                                onReleased: {
                                    const left = clipItem.trimLeft, right = clipItem.trimRight
                                    clipItem.trimLeft = 0
                                    clipItem.trimRight = 0
                                    if (left !== 0)
                                        project.trimIn(row.modelData.index, clipItem.modelData.index, left)
                                    else if (right !== 0)
                                        project.trimOut(row.modelData.index, clipItem.modelData.index, right)
                                }
                                onCanceled: { clipItem.trimLeft = 0; clipItem.trimRight = 0 }
                            }
                        }
                    }
                }
            }
        }

        // The ruler, pinned to the top while the rows scroll under it.
        Rectangle {
            id: ruler
            y: flick.contentY
            z: 20
            width: flick.contentWidth
            height: timeline.rulerHeight
            color: "#18181c"

            readonly property var steps: [1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600]
            readonly property real secondPixels: project.fps * timeline.framePixels
            readonly property int step: {
                for (let i = 0; i < steps.length; ++i)
                    if (steps[i] * secondPixels >= 90)
                        return steps[i]
                return 3600
            }
            readonly property real stepPixels: step * secondPixels
            readonly property int firstTick: Math.floor(flick.contentX / stepPixels)

            Repeater {
                model: Math.ceil(flick.width / ruler.stepPixels) + 2
                delegate: Item {
                    required property int index
                    readonly property int tick: ruler.firstTick + index
                    x: tick * ruler.stepPixels
                    height: ruler.height
                    Rectangle { width: 1; height: 8; anchors.bottom: parent.bottom; color: "#55555c" }
                    Label {
                        x: 4
                        anchors.verticalCenter: parent.verticalCenter
                        text: project.timecode(Math.round(parent.tick * ruler.step * project.fps))
                        font.pixelSize: 10
                        font.family: "monospace"
                        color: "#8c8c95"
                    }
                }
            }
            Rectangle { width: parent.width; height: 1; anchors.bottom: parent.bottom; color: "#2a2a30" }

            MouseArea {
                id: scrubber
                anchors.fill: parent
                cursorShape: Qt.IBeamCursor
                onPressed: mouse => player.seek(timeline.frameAt(mouse.x))
                onPositionChanged: mouse => { if (pressed) player.seek(timeline.frameAt(mouse.x)) }
            }
        }

        // The playhead.
        Rectangle {
            z: 30
            x: player.position * timeline.framePixels
            y: flick.contentY
            width: 2
            height: flick.height
            color: timeline.accent
            visible: project.hasTimeline
            Rectangle {
                x: -5
                width: 12
                height: 10
                color: timeline.accent
                radius: Math.min(2, theme.radius)
            }
        }
    }

    // Where a dragged track header will land.
    Rectangle {
        visible: timeline.draggedRow >= 0 && timeline.dropRow >= 0 && timeline.dropRow !== timeline.draggedRow
        z: 40
        x: 0
        width: timeline.width
        height: 3
        color: timeline.accent
        y: timeline.rowTop(timeline.dropRow > timeline.draggedRow ? timeline.dropRow + 1 : timeline.dropRow) - flick.contentY - 1
    }

    // Files dropped on the timeline land on the track under the pointer at
    // that frame, or on a new track below the last one.
    DropArea {
        id: timelineDrop
        anchors.fill: flick
        property int row: -2
        property int frame: 0
        function locate(x, y) {
            const contentY = y + flick.contentY
            row = contentY >= timeline.rowTop(timeline.tracks.length) || contentY < timeline.rulerHeight
                  ? -1 : timeline.rowAt(contentY)
            frame = timeline.snap(timeline.frameAt(x + flick.contentX))
        }
        onEntered: drag => locate(drag.x, drag.y)
        onPositionChanged: drag => locate(drag.x, drag.y)
        onDropped: drop => {
            locate(drop.x, drop.y)
            const paths = []
            for (let i = 0; i < drop.urls.length; ++i) {
                const url = drop.urls[i].toString()
                if (url.startsWith("file://"))
                    paths.push(decodeURIComponent(url.substring(7)))
            }
            if (paths.length > 0)
                timeline.filesDropped(paths, row >= 0 ? timeline.tracks[row].index : -1, frame)
            drop.accept(Qt.CopyAction)
        }
    }
    Rectangle {
        visible: timelineDrop.containsDrag && project.hasTimeline
        z: 40
        x: flick.x + timelineDrop.frame * timeline.framePixels - flick.contentX
        y: timelineDrop.row >= 0 ? timeline.rowTop(timelineDrop.row) - flick.contentY : timeline.rowTop(timeline.tracks.length) - flick.contentY
        width: 3
        height: timelineDrop.row >= 0 ? timeline.rowHeight(timeline.tracks[timelineDrop.row]) : 40
        color: timeline.accent
    }

    Label {
        anchors.centerIn: flick
        visible: !project.hasTimeline
        text: qsTr("No timeline yet")
        color: "#66666e"
    }
}
