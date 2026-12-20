import QtQuick 2.9
import QtQuick.Controls 2.2

// A button in the split-screen view; `selected` marks the active choice
SplitScreenFocusable {
    id: button
    property alias text: optionLabel.text
    property bool selected: false

    implicitWidth: Math.max(160, optionLabel.implicitWidth + 40)
    implicitHeight: 48
    color: selected ? (current ? "#7a3a1e" : "#5c2c17") : (current ? "#4d2a1a" : "#2fffffff")

    Label {
        id: optionLabel
        anchors.centerIn: parent
        font.pointSize: 13
        font.bold: button.selected
    }
}
