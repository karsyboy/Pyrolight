import QtQuick 2.9
import QtQuick.Controls 2.2

import SdlGamepadKeyNavigation 1.0
import SplitScreenManager 1.0

// A gamepad or keyboard and mouse; choosing it moves it to the next side
SplitScreenFocusable {
    id: chip
    // { id, name, keyboardMouse, side } from SplitScreenManager.devices
    property var device

    implicitWidth: chipRow.implicitWidth + 24
    implicitHeight: 40
    radius: 20

    onActivated: {
        SplitScreenManager.cycleDevice(device.id)
        if (!device.keyboardMouse) {
            SdlGamepadKeyNavigation.identifyGamepad(device.id)
        }
    }

    Row {
        id: chipRow
        anchors.centerIn: parent
        spacing: 8

        Image {
            visible: chip.device !== undefined && !chip.device.keyboardMouse
            source: "qrc:/res/ic_videogame_asset_white_48px.svg"
            sourceSize.width: 22
            sourceSize.height: 22
            anchors.verticalCenter: parent.verticalCenter
        }
        Label {
            text: chip.device !== undefined ? chip.device.name : ""
            font.pointSize: 12
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
