import QtQuick
import QtQuick.Shapes

// Small line icons drawn as shapes, so they take any color and need no files.
Item {
    id: icon
    property string name: "play"
    property color color: "white"
    implicitWidth: 18
    implicitHeight: 18

    Shape {
        anchors.centerIn: parent
        width: 24
        height: 24
        scale: Math.min(icon.width, icon.height) / 24
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            fillColor: icon.name === "play" || icon.name === "pause" || icon.name.startsWith("speaker") ? icon.color : "transparent"
            strokeColor: icon.name === "play" || icon.name === "pause" ? "transparent" : icon.color
            strokeWidth: 2
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg {
                path: icon.name === "play" ? "M 7 4.5 L 19.5 12 L 7 19.5 Z"
                    : icon.name === "pause" ? "M 6 5 L 10 5 L 10 19 L 6 19 Z M 14 5 L 18 5 L 18 19 L 14 19 Z"
                    : icon.name.startsWith("eye") ? "M 2 12 C 5 6 19 6 22 12 C 19 18 5 18 2 12 Z"
                    : icon.name.startsWith("speaker") ? "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z"
                    : ""
            }
        }
        ShapePath {
            fillColor: "transparent"
            strokeColor: icon.name.startsWith("eye") || icon.name === "speaker" ? icon.color : "transparent"
            strokeWidth: 2
            capStyle: ShapePath.RoundCap
            PathSvg {
                path: icon.name.startsWith("eye") ? "M 15 12 A 3 3 0 1 1 9 12 A 3 3 0 1 1 15 12"
                    : icon.name === "speaker" ? "M 15.5 9 Q 17.5 12 15.5 15 M 18 6.5 Q 22 12 18 17.5"
                    : ""
            }
        }
        ShapePath {
            fillColor: "transparent"
            strokeColor: icon.name.endsWith("Off") ? icon.color : "transparent"
            strokeWidth: 2
            capStyle: ShapePath.RoundCap
            PathSvg { path: icon.name === "speakerOff" ? "M 15 9 L 21 15 M 21 9 L 15 15" : "M 4 4 L 20 20" }
        }
    }
}
