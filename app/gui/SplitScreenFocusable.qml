import QtQuick 2.9

// A control in the split-screen view's highlight grid. The view's current
// item draws an accent border; clicking it makes it current and activates it.
Rectangle {
    id: focusable

    // The SplitScreenView that owns the highlight
    property Item view
    readonly property bool current: view !== null && view.currentItem === focusable
    signal activated()

    radius: 6
    color: current ? "#4d2a1a" : "#2fffffff"
    border.width: current ? 3 : 1
    border.color: current ? "#ff7a3d" : "#30ffffff"

    MouseArea {
        anchors.fill: parent
        onClicked: {
            focusable.view.forceActiveFocus()
            focusable.view.currentItem = focusable
            focusable.activated()
        }
    }
}
