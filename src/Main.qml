import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import OmarchyCut

// A plain toplevel window with a small minimum size, so Hyprland can tile,
// float, move and resize it like every other window.
ApplicationWindow {
    id: win
    width: 1280
    height: 820
    minimumWidth: 480
    minimumHeight: 360
    visible: true
    title: project.hasTimeline ? (project.dirty ? "• " : "") + project.title + " — Omarchy Cut" : "Omarchy Cut"
    color: "#0e0e10"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    property bool helpVisible: false
    // The preview can live in its own window, on another monitor.
    property bool previewDetached: false
    // Preview zoom: Fit scales the canvas to the pane; custom zoom shows real
    // canvas pixels (e.g. 1.0 = 100% actual size, 0.5 = 50%).
    property bool previewFit: true
    property real previewZoom: 1.0
    function setPreviewFit() {
        previewFit = true
    }
    function setPreviewZoom(z) {
        const clamped = Math.max(0.10, Math.min(2.00, z))
        previewFit = false
        previewZoom = clamped
        Qt.callLater(previewArea.centerPreview)
    }
    onPreviewDetachedChanged: {
        if (previewDetached) {
            previewWindow.show()
            previewWindow.raise()
        } else {
            previewWindow.hide()
        }
    }
    property bool closing: false
    // Runs once a save picked in the dialog succeeds.
    property var afterSave: null
    // What to do once the user agrees to lose unsaved changes.
    property var pendingAction: null

    function showMessage(text, isError) {
        toast.text = text
        toast.isError = !!isError
        toast.open()
        toastTimer.restart()
    }
    function hasUnsavedWork() { return (project.hasTimeline && project.dirty) || exporter.running }
    function whenSafe(action) {
        if (!hasUnsavedWork()) {
            action()
            return
        }
        pendingAction = action
        discardDialog.open()
    }
    function quit() {
        whenSafe(() => {
            exporter.cancel()
            win.closing = true
            Qt.quit()
        })
    }
    function suggestedPath(suffix) {
        const base = project.path !== "" ? project.path.replace(/\.mlt$/i, "") : ""
        return base !== "" ? base + suffix : ""
    }
    function save() {
        if (!project.hasTimeline)
            return
        if (project.path === "")
            picker.saveFile("save", qsTr("Save project"), "project", "")
        else if (project.save())
            showMessage(qsTr("Saved %1").arg(project.title))
    }
    function saveAs() {
        if (project.hasTimeline)
            picker.saveFile("save", qsTr("Save project as"), "project", project.path)
    }
    function exportVideo() {
        if (!project.hasTimeline || exporter.running)
            return
        picker.saveFile("export", qsTr("Export video"), "video", suggestedPath(".mp4"))
    }
    function openFile(path) {
        if (/\.mlt$/i.test(path))
            whenSafe(() => project.open(path))
        else if (project.hasTimeline)
            project.addMedia(path, timeline.selectedTrack)
        else
            project.open(path)
    }
    // Drops: a project opens; media dropped on the preview goes on a new
    // track at the playhead, and media dropped on the timeline goes where it
    // was dropped (track -1: a new track at that frame). Several files line
    // up one after another.
    function dropFiles(paths, track, position) {
        const projects = paths.filter(p => /\.mlt$/i.test(p))
        const media = paths.filter(p => !/\.mlt$/i.test(p))
        if (projects.length > 0 && (media.length === 0 || !project.hasTimeline)) {
            openFile(projects[0])
            return
        }
        if (!project.hasTimeline) {
            project.open(media.shift())
            media.forEach(p => project.addMedia(p))
            return
        }
        let target = track
        let at = position
        for (const path of media) {
            if (target < 0)
                target = project.addMediaOnNewTrack(path, at)
            else if (!project.addMediaAt(path, target, at))
                continue
            if (target < 0)
                return
            timeline.selectedTrack = target
            at = clipEnd(target, at)
        }
    }
    function clipEnd(track, position) {
        const index = project.clipAt(track, position)
        for (const t of project.tracks)
            if (t.index === track)
                for (const c of t.clips)
                    if (c.index === index)
                        return c.start + c.length
        return position
    }
    function seekEdit(direction) {
        const points = project.editPoints
        const here = player.position
        if (direction > 0) {
            for (let i = 0; i < points.length; ++i)
                if (points[i] > here) { player.seek(points[i]); return }
            player.seek(project.length - 1)
        } else {
            for (let i = points.length - 1; i >= 0; --i)
                if (points[i] < here) { player.seek(points[i]); return }
            player.seek(0)
        }
    }
    function splitHere() {
        const here = player.position
        if (timeline.selectedTrack >= 0 && project.clipAt(timeline.selectedTrack, here) >= 0)
            project.split(timeline.selectedTrack, here)
        else
            project.splitAll(here)
    }
    function removeSelected(ripple) {
        if (timeline.selectedTrack < 0 || timeline.selectedClip < 0)
            return
        if (ripple)
            project.rippleDelete(timeline.selectedTrack, timeline.selectedClip)
        else
            project.lift(timeline.selectedTrack, timeline.selectedClip)
        timeline.selectedClip = -1
    }

    onClosing: close => {
        if (closing || !hasUnsavedWork())
            return
        close.accepted = false
        quit()
    }

    Connections {
        target: picker
        function onPicked(purpose, paths) {
            if (purpose === "open") {
                win.openFile(paths[0])
            } else if (purpose === "add") {
                for (let i = 0; i < paths.length; ++i)
                    project.addMedia(paths[i], timeline.selectedTrack)
            } else if (purpose === "save") {
                const next = win.afterSave
                win.afterSave = null
                if (project.saveAs(paths[0])) {
                    win.showMessage(qsTr("Saved %1").arg(project.title))
                    if (next)
                        next()
                }
            } else if (purpose === "export") {
                exporter.start(paths[0])
            }
        }
        function onFailed(message) { win.showMessage(message, true) }
    }
    Connections {
        target: project
        function onErrorOccurred(message) { win.showMessage(message, true) }
        function onTractorReplaced() { timeline.selectedClip = -1 }
        function onPathChanged() { if (project.path === "") timeline.selectedTrack = -1 }
    }
    Connections {
        target: exporter
        function onFailed(message) { win.showMessage(message, true) }
        function onFinished(output) { win.showMessage(qsTr("Exported %1").arg(output)) }
    }

    readonly property bool editingText: activeFocusItem !== null && activeFocusItem.cursorPosition !== undefined

    // Every key, application-wide. Buttons never take focus, so Space always
    // reaches the player; disabled while typing into a text field.
    Shortcut { sequences: ["?", "Shift+?", "F1"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "P"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: if (project.hasTimeline || win.previewDetached) win.previewDetached = !win.previewDetached }
    Shortcut { sequence: "Esc"; onActivated: { if (resolutionPopup.visible) resolutionPopup.close(); else if (win.helpVisible) win.helpVisible = false; else timeline.selectedClip = -1 } }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.quit() }
    Shortcut { sequence: "Space"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.toggle() }
    Shortcut { sequence: "K"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.shuttle(0) }
    Shortcut { sequence: "L"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.shuttle(1) }
    Shortcut { sequence: "J"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.shuttle(-1) }
    Shortcut { sequence: "Right"; context: Qt.ApplicationShortcut; enabled: !win.editingText; autoRepeat: true; onActivated: player.step(1) }
    Shortcut { sequence: "Left"; context: Qt.ApplicationShortcut; enabled: !win.editingText; autoRepeat: true; onActivated: player.step(-1) }
    Shortcut { sequence: "Shift+Right"; context: Qt.ApplicationShortcut; enabled: !win.editingText; autoRepeat: true; onActivated: player.step(Math.round(project.fps)) }
    Shortcut { sequence: "Shift+Left"; context: Qt.ApplicationShortcut; enabled: !win.editingText; autoRepeat: true; onActivated: player.step(-Math.round(project.fps)) }
    Shortcut { sequence: "Down"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.seekEdit(1) }
    Shortcut { sequence: "Up"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.seekEdit(-1) }
    Shortcut { sequence: "Home"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.seek(0) }
    Shortcut { sequence: "End"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: player.seek(project.length - 1) }
    Shortcut { sequence: "S"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.splitHere() }
    Shortcut { sequences: ["Delete", "Backspace"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.removeSelected(false) }
    Shortcut { sequences: ["Shift+Delete", "Shift+Backspace", "X"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.removeSelected(true) }
    Shortcut { sequences: [StandardKey.Undo]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: project.undo() }
    Shortcut { sequences: ["Ctrl+Shift+Z", "Ctrl+Y"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: project.redo() }
    Shortcut { sequences: [StandardKey.Open]; context: Qt.ApplicationShortcut; onActivated: picker.openFiles("open", qsTr("Open a project or media"), "any", false) }
    Shortcut { sequences: ["A", "Ctrl+I"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: picker.openFiles("add", qsTr("Add media to the timeline"), "media", true) }
    Shortcut { sequences: [StandardKey.Save]; context: Qt.ApplicationShortcut; onActivated: win.save() }
    Shortcut { sequence: "Ctrl+Shift+S"; context: Qt.ApplicationShortcut; onActivated: win.saveAs() }
    Shortcut { sequences: ["Ctrl+E", "E"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: win.exportVideo() }
    Shortcut { sequences: ["=", "+", "Ctrl+="]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: timeline.zoom(1.5) }
    Shortcut { sequences: ["-", "Ctrl+-"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: timeline.zoom(1 / 1.5) }
    Shortcut { sequences: ["0", "\\"]; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: timeline.fit() }
    Shortcut { sequence: "T"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: { const t = project.addTrack(false); if (t >= 0) timeline.selectedTrack = t } }
    Shortcut { sequence: "Shift+T"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: { const t = project.addTrack(true); if (t >= 0) timeline.selectedTrack = t } }
    Shortcut { sequence: "H"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: project.toggleHidden(timeline.selectedTrack) }
    Shortcut { sequence: "M"; context: Qt.ApplicationShortcut; enabled: !win.editingText; onActivated: project.toggleMuted(timeline.selectedTrack) }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header: project, export progress, and the few actions that
            // also have keys.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                color: "#141417"
                // Omarchy windows have no title bar; this bar stands in for
                // one, handing the drag to Hyprland as a window move.
                DragHandler {
                    target: null
                    onActiveChanged: if (active) win.startSystemMove()
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 8
                    spacing: 4
                    Label {
                        text: project.hasTimeline ? (project.dirty ? "• " : "") + project.title : "Omarchy Cut"
                        font.pixelSize: 15
                        font.bold: true
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    ToolButton {
                        id: resolutionButton
                        visible: project.hasTimeline
                        enabled: !exporter.running
                        focusPolicy: Qt.NoFocus
                        text: qsTr("%1×%2 · %3 fps").arg(project.width).arg(project.height)
                              .arg(project.fps.toLocaleString(Qt.locale(), 'f', project.fps % 1 === 0 ? 0 : 2))
                        font.pixelSize: 12
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Change canvas resolution")
                        Layout.rightMargin: 4
                        contentItem: RowLayout {
                            spacing: 4
                            Label {
                                text: resolutionButton.text
                                color: resolutionButton.hovered || resolutionPopup.visible ? theme.accent : "#a8a8b2"
                                font.pixelSize: 12
                            }
                            Label {
                                text: "▾"
                                color: resolutionButton.hovered || resolutionPopup.visible ? theme.accent : "#787882"
                                font.pixelSize: 10
                            }
                        }
                        onClicked: {
                            if (resolutionPopup.visible)
                                resolutionPopup.close()
                            else
                                resolutionPopup.open()
                        }
                    }
                    RowLayout {
                        visible: project.hasTimeline && !win.previewDetached
                        spacing: 2
                        Layout.rightMargin: 6
                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: 18
                            Layout.rightMargin: 4
                            color: "#26262e"
                        }
                        ToolButton {
                            text: qsTr("Fit")
                            focusPolicy: Qt.NoFocus
                            font.pixelSize: 12
                            leftPadding: 7
                            rightPadding: 7
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Scale preview to fit window")
                            contentItem: Label {
                                text: parent.text
                                font.pixelSize: 12
                                font.bold: win.previewFit
                                color: win.previewFit ? theme.accent : (parent.hovered ? "#e4e4e8" : "#8c8c95")
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: win.setPreviewFit()
                        }
                        ToolButton {
                            text: "50%"
                            focusPolicy: Qt.NoFocus
                            font.pixelSize: 12
                            leftPadding: 7
                            rightPadding: 7
                            readonly property bool active: !win.previewFit && Math.round(win.previewZoom * 100) === 50
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Preview at 50% size")
                            contentItem: Label {
                                text: parent.text
                                font.pixelSize: 12
                                font.bold: parent.active
                                color: parent.active ? theme.accent : (parent.hovered ? "#e4e4e8" : "#8c8c95")
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: win.setPreviewZoom(0.5)
                        }
                        ToolButton {
                            text: "100%"
                            focusPolicy: Qt.NoFocus
                            font.pixelSize: 12
                            leftPadding: 7
                            rightPadding: 7
                            readonly property bool active: !win.previewFit && Math.round(win.previewZoom * 100) === 100
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Preview at 100% actual canvas pixels")
                            contentItem: Label {
                                text: parent.text
                                font.pixelSize: 12
                                font.bold: parent.active
                                color: parent.active ? theme.accent : (parent.hovered ? "#e4e4e8" : "#8c8c95")
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: win.setPreviewZoom(1.0)
                        }
                        Slider {
                            id: previewZoomSlider
                            visible: win.width >= 940
                            Layout.preferredWidth: 88
                            focusPolicy: Qt.NoFocus
                            from: 0.10
                            to: 2.00
                            stepSize: 0.05
                            value: win.previewFit ? Math.max(from, Math.min(to, previewArea.fitScale)) : win.previewZoom
                            onMoved: win.setPreviewZoom(value)
                        }
                        Label {
                            visible: win.width >= 940
                            text: Math.round(previewArea.effectiveScale * 100) + "%"
                            color: "#8c8c95"
                            font.pixelSize: 11
                            Layout.preferredWidth: 36
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                    RowLayout {
                        visible: exporter.running
                        spacing: 6
                        ProgressBar {
                            value: exporter.progress
                            Layout.preferredWidth: 120
                        }
                        Label {
                            text: qsTr("Exporting %1%").arg(Math.round(exporter.progress * 100))
                            font.pixelSize: 12
                        }
                        ToolButton {
                            text: qsTr("Cancel")
                            focusPolicy: Qt.NoFocus
                            onClicked: exporter.cancel()
                        }
                    }
                    ToolButton { text: qsTr("Open"); focusPolicy: Qt.NoFocus; onClicked: picker.openFiles("open", qsTr("Open a project or media"), "any", false) }
                    ToolButton { text: qsTr("Add"); focusPolicy: Qt.NoFocus; onClicked: picker.openFiles("add", qsTr("Add media to the timeline"), "media", true) }
                    ToolButton { text: qsTr("Save"); focusPolicy: Qt.NoFocus; enabled: project.hasTimeline; onClicked: win.save() }
                    ToolButton { text: qsTr("Export"); focusPolicy: Qt.NoFocus; enabled: project.hasTimeline && !exporter.running; onClicked: win.exportVideo() }
                    ToolButton { text: "?"; focusPolicy: Qt.NoFocus; onClicked: win.helpVisible = !win.helpVisible }
                }
            }

            SplitView {
                orientation: Qt.Vertical
                Layout.fillWidth: true
                Layout.fillHeight: true

                // Preview, with the selected clip's properties beside it.
                SplitView {
                    orientation: Qt.Horizontal
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 120

                Item {
                    id: previewArea
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 160

                    readonly property real fitScale: Math.min(
                        Math.max(1, previewFlick.width - 20) / Math.max(1, project.width),
                        Math.max(1, previewFlick.height - 20) / Math.max(1, project.height)
                    )
                    readonly property real effectiveScale: Math.max(0.01, win.previewFit ? fitScale : win.previewZoom)
                    readonly property real canvasWidth: Math.max(1, Math.round(project.width * effectiveScale))
                    readonly property real canvasHeight: Math.max(1, Math.round(project.height * effectiveScale))
                    readonly property bool canMoveClip: clipProps.visible && !!clipProps.props.hasVideo && !win.previewDetached

                    function centerPreview() {
                        previewFlick.contentX = Math.max(0, (previewFlick.contentWidth - previewFlick.width) / 2)
                        previewFlick.contentY = Math.max(0, (previewFlick.contentHeight - previewFlick.height) / 2)
                    }
                    Connections {
                        target: project
                        function onProfileChanged() {
                            if (!win.previewFit)
                                Qt.callLater(previewArea.centerPreview)
                        }
                    }

                    Rectangle { anchors.fill: parent; color: "#08080a" }

                    Flickable {
                        id: previewFlick
                        anchors.fill: parent
                        visible: project.hasTimeline && !win.previewDetached
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        interactive: !previewArea.canMoveClip && (contentWidth > width || contentHeight > height)
                        contentWidth: Math.max(width, previewArea.canvasWidth + 20)
                        contentHeight: Math.max(height, previewArea.canvasHeight + 20)
                        ScrollBar.horizontal: ScrollBar { policy: previewFlick.contentWidth > previewFlick.width ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
                        ScrollBar.vertical: ScrollBar { policy: previewFlick.contentHeight > previewFlick.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }

                        VideoOutput {
                            id: video
                            x: Math.round((previewFlick.contentWidth - width) / 2)
                            y: Math.round((previewFlick.contentHeight - height) / 2)
                            width: previewArea.canvasWidth
                            height: previewArea.canvasHeight
                            visible: !win.previewDetached
                            source: win.previewDetached ? null : player
                            aspect: project.displayAspect
                        }
                        // Canvas boundary outline so actual canvas pixel edges are always clear.
                        Rectangle {
                            x: video.x + video.pictureRect.x - 1
                            y: video.y + video.pictureRect.y - 1
                            width: video.pictureRect.width + 2
                            height: video.pictureRect.height + 2
                            color: "transparent"
                            border.color: "#383844"
                        }
                        // The selected clip's frame, drawn over the picture.
                        Rectangle {
                            visible: previewArea.canMoveClip
                            readonly property real scale: video.pictureRect.width / Math.max(1, project.width)
                            x: video.x + video.pictureRect.x + clipProps.rect.x * scale
                            y: video.y + video.pictureRect.y + clipProps.rect.y * scale
                            width: clipProps.rect.width * scale
                            height: clipProps.rect.height * scale
                            rotation: clipProps.rect.rotation
                            color: "transparent"
                            border.color: theme.accent
                            border.width: 1
                            opacity: 0.85
                        }
                    }

                    WheelHandler {
                        enabled: project.hasTimeline && !win.previewDetached
                        acceptedModifiers: Qt.ControlModifier
                        onWheel: event => {
                            const step = event.angleDelta.y > 0 ? 1.15 : 1 / 1.15
                            win.setPreviewZoom(previewArea.effectiveScale * step)
                        }
                    }
                    TapHandler {
                        enabled: project.hasTimeline
                        onDoubleTapped: win.previewDetached = !win.previewDetached
                    }
                    // Dragging the picture moves the selected clip.
                    DragHandler {
                        target: null
                        enabled: previewArea.canMoveClip
                        cursorShape: Qt.SizeAllCursor
                        onActiveChanged: active ? clipProps.beginDrag() : clipProps.endDrag()
                        onTranslationChanged: {
                            if (active && video.pictureRect.width > 0)
                                clipProps.moveBy(translation.x * project.width / video.pictureRect.width,
                                                 translation.y * project.height / video.pictureRect.height)
                        }
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 8
                        visible: win.previewDetached
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("The preview is in its own window")
                            font.pixelSize: 16
                            color: "#cfcfd4"
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Press P or double-click here to bring it back.")
                            color: "#8c8c95"
                        }
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 10
                        visible: !project.hasTimeline
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Drop a video or an MLT project here")
                            font.pixelSize: 18
                            color: "#cfcfd4"
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("or press Ctrl+O to open one. Shotcut projects open as they are.")
                            color: "#8c8c95"
                        }
                    }
                    Label {
                        anchors.bottom: parent.bottom
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottomMargin: 14
                        visible: player.error !== ""
                        text: player.error
                        color: "#ff6b6b"
                        wrapMode: Text.WordWrap
                        width: Math.min(implicitWidth, parent.width - 40)
                        horizontalAlignment: Text.AlignHCenter
                    }
                    DropArea {
                        id: drop
                        anchors.fill: parent
                        onDropped: event => {
                            const paths = []
                            for (let i = 0; i < event.urls.length; ++i) {
                                const url = event.urls[i].toString()
                                if (url.startsWith("file://"))
                                    paths.push(decodeURIComponent(url.substring(7)))
                            }
                            if (paths.length > 0)
                                win.dropFiles(paths, -1, player.position)
                            event.accept(Qt.CopyAction)
                        }
                    }
                    Rectangle {
                        anchors.fill: parent
                        visible: drop.containsDrag
                        color: "transparent"
                        border.color: theme.accent
                        border.width: 2
                    }
                }

                ClipProperties {
                    id: clipProps
                    visible: project.hasTimeline && timeline.selectedClip >= 0
                    track: timeline.selectedTrack
                    clip: timeline.selectedClip
                    SplitView.preferredWidth: 330
                    SplitView.minimumWidth: 240
                }
                }

                // Transport and timeline.
                ColumnLayout {
                    SplitView.preferredHeight: 300
                    SplitView.minimumHeight: 120
                    spacing: 0

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        color: "#141417"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 12
                            spacing: 8
                            ToolButton {
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline
                                implicitWidth: 40
                                contentItem: Icon { name: player.playing ? "pause" : "play"; color: project.hasTimeline ? theme.accent : "#55555c" }
                                onClicked: player.toggle()
                                ToolTip.visible: hovered
                                ToolTip.text: player.playing ? qsTr("Pause (Space)") : qsTr("Play (Space)")
                            }
                            Label {
                                text: project.timecode(player.position) + "  /  " + project.timecode(project.length)
                                font.family: "monospace"
                                font.pixelSize: 13
                            }
                            Label {
                                visible: player.playing && player.speed !== 1
                                text: qsTr("%1×").arg(player.speed.toLocaleString(Qt.locale(), 'f', 0))
                                color: theme.accent
                                font.bold: true
                            }
                            Item { Layout.fillWidth: true }
                            // Zoom, also on + and - and Ctrl+wheel.
                            ToolButton {
                                text: "−"
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline
                                onClicked: timeline.zoom(1 / 1.5)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Zoom out (-)")
                            }
                            Slider {
                                id: zoomSlider
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline
                                Layout.preferredWidth: 140
                                from: Math.log(timeline.minimumZoom)
                                to: Math.log(timeline.maximumZoom)
                                value: Math.log(timeline.framePixels)
                                onMoved: timeline.setZoom(Math.exp(value))
                            }
                            ToolButton {
                                text: "+"
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline
                                onClicked: timeline.zoom(1.5)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Zoom in (+)")
                            }
                            ToolButton {
                                text: qsTr("Fit")
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline
                                onClicked: timeline.fit()
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Fit the timeline to the window (0)")
                            }
                            ToolButton {
                                focusPolicy: Qt.NoFocus
                                enabled: project.hasTimeline || win.previewDetached
                                text: win.previewDetached ? qsTr("Dock preview") : qsTr("Pop out preview")
                                font.pixelSize: 12
                                onClicked: win.previewDetached = !win.previewDetached
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Put the preview in its own window, to move to another monitor (P)")
                            }
                            Label {
                                visible: timeline.selectedTrack >= 0
                                text: qsTr("Track %1").arg(timeline.trackName(timeline.selectedTrack))
                                color: "#8c8c95"
                                font.pixelSize: 12
                            }
                        }
                    }

                    TimelinePanel {
                        id: timeline
                        onAddMediaRequested: picker.openFiles("add", qsTr("Add media to the timeline"), "media", true)
                        onFilesDropped: (paths, track, position) => win.dropFiles(paths, track, position)
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                    }
                }
            }
        }

        HelpOverlay {
            anchors.fill: parent
            visible: win.helpVisible
            onDismissed: win.helpVisible = false
        }
    }

    PreviewWindow {
        id: previewWindow
        onDock: win.previewDetached = false
    }

    Dialog {
        id: discardDialog
        anchors.centerIn: parent
        modal: true
        title: exporter.running ? qsTr("An export is still running") : qsTr("Unsaved changes")
        width: Math.min(440, win.width - 32)
        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: exporter.running ? qsTr("Stop the export and continue?")
                                   : qsTr("%1 has changes that are not saved.").arg(project.title)
        }
        footer: DialogButtonBox {
            Button {
                text: qsTr("Save")
                visible: !exporter.running
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
                focusPolicy: Qt.NoFocus
            }
            Button {
                text: exporter.running ? qsTr("Stop export") : qsTr("Discard")
                DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
                focusPolicy: Qt.NoFocus
            }
            Button {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
                focusPolicy: Qt.NoFocus
            }
            onAccepted: {
                // Save, then carry on with what was asked.
                const action = win.pendingAction
                win.pendingAction = null
                discardDialog.close()
                if (project.path !== "") {
                    if (project.save() && action)
                        action()
                } else {
                    win.afterSave = action
                    win.save()
                }
            }
            onRejected: { win.pendingAction = null; discardDialog.close() }
            onClicked: button => {
                if (button.DialogButtonBox.buttonRole === DialogButtonBox.DestructiveRole) {
                    const action = win.pendingAction
                    win.pendingAction = null
                    discardDialog.close()
                    exporter.cancel()
                    project.close()
                    if (action)
                        action()
                }
            }
        }
    }


    Popup {
        id: resolutionPopup
        parent: Overlay.overlay
        x: Math.max(8, Math.min(win.width - width - 8, resolutionButton.mapToItem(Overlay.overlay, 0, 0).x + resolutionButton.width - width))
        y: 46
        width: 344
        padding: 14
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        readonly property var standardPresets: [
            { label: "720p",  lw: 1280, lh: 720,  pw: 720,  ph: 1280 },
            { label: "1080p", lw: 1920, lh: 1080, pw: 1080, ph: 1920 },
            { label: "2K",    lw: 2560, lh: 1440, pw: 1440, ph: 2560 },
            { label: "4K",    lw: 3840, lh: 2160, pw: 2160, ph: 3840 }
        ]
        readonly property var squarePresets: [
            { w: 1080, h: 1080 },
            { w: 1440, h: 1440 }
        ]

        function applyResolution(w, h) {
            if (!project.hasTimeline || exporter.running)
                return
            if (project.setResolution(w, h)) {
                resolutionPopup.close()
                win.contentItem.forceActiveFocus()
            }
        }
        function applyCustom() {
            const w = parseInt(customWidthField.text, 10)
            const h = parseInt(customHeightField.text, 10)
            if (isNaN(w) || isNaN(h))
                return
            applyResolution(w, h)
        }

        onAboutToShow: {
            const pos = resolutionButton.mapToItem(Overlay.overlay, 0, 0)
            x = Math.max(8, Math.min(win.width - width - 8, pos.x + resolutionButton.width - width))
            customWidthField.text = String(project.width)
            customHeightField.text = String(project.height)
        }
        onClosed: win.contentItem.forceActiveFocus()

        background: Rectangle {
            color: "#18181d"
            border.color: "#2c2c34"
            radius: Math.min(8, theme.radius + 2)
        }

        ColumnLayout {
            width: parent.width
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: qsTr("Canvas resolution")
                    font.pixelSize: 13
                    font.bold: true
                    color: "#e4e4e8"
                    Layout.fillWidth: true
                }
                ToolButton {
                    text: qsTr("Swap")
                    focusPolicy: Qt.NoFocus
                    font.pixelSize: 12
                    ToolTip.visible: hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("Swap width and height")
                    onClicked: resolutionPopup.applyResolution(project.height, project.width)
                }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 3
                columnSpacing: 6
                rowSpacing: 6

                Item { Layout.preferredWidth: 44 }
                Label {
                    text: qsTr("Landscape")
                    color: "#8c8c95"
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                Label {
                    text: qsTr("Portrait")
                    color: "#8c8c95"
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }

                Repeater {
                    model: resolutionPopup.standardPresets
                    delegate: Label {
                        required property var modelData
                        required property int index
                        text: modelData.label
                        color: "#a8a8b2"
                        font.pixelSize: 12
                        font.bold: true
                        Layout.row: index + 1
                        Layout.column: 0
                        Layout.alignment: Qt.AlignVCenter
                    }
                }
                Repeater {
                    model: resolutionPopup.standardPresets
                    delegate: Button {
                        required property var modelData
                        required property int index
                        readonly property bool active: project.width === modelData.lw && project.height === modelData.lh
                        text: modelData.lw + "×" + modelData.lh
                        focusPolicy: Qt.NoFocus
                        flat: !active
                        highlighted: active
                        font.pixelSize: 12
                        implicitHeight: 32
                        Layout.row: index + 1
                        Layout.column: 1
                        Layout.fillWidth: true
                        onClicked: resolutionPopup.applyResolution(modelData.lw, modelData.lh)
                    }
                }
                Repeater {
                    model: resolutionPopup.standardPresets
                    delegate: Button {
                        required property var modelData
                        required property int index
                        readonly property bool active: project.width === modelData.pw && project.height === modelData.ph
                        text: modelData.pw + "×" + modelData.ph
                        focusPolicy: Qt.NoFocus
                        flat: !active
                        highlighted: active
                        font.pixelSize: 12
                        implicitHeight: 32
                        Layout.row: index + 1
                        Layout.column: 2
                        Layout.fillWidth: true
                        onClicked: resolutionPopup.applyResolution(modelData.pw, modelData.ph)
                    }
                }

                Label {
                    text: qsTr("Square")
                    color: "#a8a8b2"
                    font.pixelSize: 12
                    font.bold: true
                    Layout.row: 5
                    Layout.column: 0
                    Layout.alignment: Qt.AlignVCenter
                }
                Repeater {
                    model: resolutionPopup.squarePresets
                    delegate: Button {
                        required property var modelData
                        required property int index
                        readonly property bool active: project.width === modelData.w && project.height === modelData.h
                        text: modelData.w + "×" + modelData.h
                        focusPolicy: Qt.NoFocus
                        flat: !active
                        highlighted: active
                        font.pixelSize: 12
                        implicitHeight: 32
                        Layout.row: 5
                        Layout.column: index + 1
                        Layout.fillWidth: true
                        onClicked: resolutionPopup.applyResolution(modelData.w, modelData.h)
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: "#26262e"
            }

            Label {
                text: qsTr("Custom")
                color: "#8c8c95"
                font.pixelSize: 11
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                TextField {
                    id: customWidthField
                    Layout.fillWidth: true
                    implicitHeight: 36
                    topPadding: 6
                    bottomPadding: 6
                    Material.containerStyle: Material.Outlined
                    placeholderText: qsTr("Width")
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 16; top: 16384 }
                    selectByMouse: true
                    font.pixelSize: 12
                    onAccepted: resolutionPopup.applyCustom()
                }
                Label {
                    text: "×"
                    color: "#8c8c95"
                    font.pixelSize: 13
                }
                TextField {
                    id: customHeightField
                    Layout.fillWidth: true
                    implicitHeight: 36
                    topPadding: 6
                    bottomPadding: 6
                    Material.containerStyle: Material.Outlined
                    placeholderText: qsTr("Height")
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 16; top: 16384 }
                    selectByMouse: true
                    font.pixelSize: 12
                    onAccepted: resolutionPopup.applyCustom()
                }
                Button {
                    text: qsTr("Apply")
                    focusPolicy: Qt.NoFocus
                    highlighted: true
                    font.pixelSize: 12
                    implicitHeight: 36
                    enabled: customWidthField.acceptableInput && customHeightField.acceptableInput
                    onClicked: resolutionPopup.applyCustom()
                }
            }
        }
    }

    Popup {
        id: toast
        property string text: ""
        property bool isError: false
        x: (win.width - width) / 2
        y: win.height - height - 24
        width: Math.min(toastLabel.implicitWidth + 32, win.width - 32)
        padding: 12
        closePolicy: Popup.CloseOnPressOutside
        background: Rectangle {
            color: toast.isError ? "#3a1416" : "#1c1c21"
            border.color: toast.isError ? "#ff6b6b" : theme.accent
            radius: Math.min(6, theme.radius)
        }
        Label {
            id: toastLabel
            width: parent.width
            text: toast.text
            wrapMode: Text.WordWrap
        }
        Timer {
            id: toastTimer
            interval: toast.isError ? 7000 : 2500
            onTriggered: toast.close()
        }
    }
}
