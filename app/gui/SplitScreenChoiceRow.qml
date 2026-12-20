import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.11

// A labelled value that opens a list to choose from (PC, app, profile)
SplitScreenFocusable {
    property alias label: choiceLabel.text
    property alias value: choiceValue.text

    Layout.fillWidth: true
    implicitHeight: 52

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 10

        Label {
            id: choiceLabel
            font.pointSize: 12
            opacity: 0.7
            Layout.preferredWidth: 80
        }
        Label {
            id: choiceValue
            font.pointSize: 14
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        Label {
            text: "›"
            font.pointSize: 18
            opacity: 0.7
        }
    }
}
