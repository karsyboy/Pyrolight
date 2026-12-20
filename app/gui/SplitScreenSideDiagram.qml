import QtQuick 2.9

// A small screen with one side's half lit
Item {
    id: diagram
    property int side
    property bool vertical: true

    implicitWidth: 44
    implicitHeight: 28

    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.color: "#a0ffffff"
        border.width: 2
        radius: 3
    }
    Rectangle {
        color: "#ff7a3d"
        radius: 1
        x: diagram.vertical ? (diagram.side === 0 ? 4 : diagram.width / 2 + 1) : 4
        y: diagram.vertical ? 4 : (diagram.side === 0 ? 4 : diagram.height / 2 + 1)
        width: diagram.vertical ? diagram.width / 2 - 5 : diagram.width - 8
        height: diagram.vertical ? diagram.height - 8 : diagram.height / 2 - 5
    }
}
