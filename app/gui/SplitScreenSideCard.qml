import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.11

import SplitScreenManager 1.0

// One side's PC, app, video codec and controls
Rectangle {
    id: card

    // The SplitScreenView: its choices, picker and highlight
    property Item view
    property int side
    property alias pcRow: pcRow
    property alias appRow: appRow
    property alias codecRow: codecRow

    function chipItems() {
        var items = []
        for (var i = 0; i < chipRepeater.count; i++) {
            var item = chipRepeater.itemAt(i)
            if (item && item.visible) {
                items.push(item)
            }
        }
        return items
    }

    Layout.fillWidth: true
    Layout.preferredWidth: 1
    implicitHeight: cardColumn.implicitHeight + 32
    radius: 10
    color: "#262626"

    ColumnLayout {
        id: cardColumn
        x: 16
        y: 16
        width: card.width - 32
        spacing: 10

        RowLayout {
            spacing: 12
            SplitScreenSideDiagram {
                side: card.side
                vertical: card.view.vertical
            }
            ColumnLayout {
                spacing: 0
                Label {
                    text: card.view.sideLabel(card.side)
                    font.pointSize: 18
                    font.bold: true
                }
                Label {
                    visible: card.view.videoSettings.sideWidth !== undefined
                    text: qsTr("%1x%2 · %3 FPS").arg(card.view.videoSettings.sideWidth)
                            .arg(card.view.videoSettings.sideHeight).arg(card.view.videoSettings.fps)
                    font.pointSize: 11
                    opacity: 0.7
                }
                Label {
                    visible: card.view.videoSettings.combinedKbps !== undefined
                    text: card.view.limitedSideBitrate(card.side) < card.view.sideBitrate(card.side)
                          ? qsTr("%1 Mbps video (link limited from %2)").arg(card.view.limitedSideBitrate(card.side) / 1000)
                                .arg(card.view.sideBitrate(card.side) / 1000)
                          : qsTr("%1 Mbps video · half the budget").arg(card.view.sideBitrate(card.side) / 1000)
                    font.pointSize: 11
                    opacity: 0.7
                }
            }
        }

        SplitScreenChoiceRow {
            id: pcRow
            view: card.view
            label: qsTr("PC")
            value: card.view.nameOf(card.view.hosts, card.view.sideHost[card.side], qsTr("Choose a PC"))
            onActivated: card.view.choosePc(card.side, pcRow)
        }

        SplitScreenChoiceRow {
            id: appRow
            view: card.view
            label: qsTr("App")
            value: card.view.nameOf(card.view.sideApps[card.side], card.view.sideApp[card.side], qsTr("Choose an app"))
            onActivated: card.view.chooseApp(card.side, appRow)
        }

        SplitScreenChoiceRow {
            id: codecRow
            view: card.view
            label: qsTr("Codec")
            value: card.view.codecName(card.side)
            onActivated: card.view.chooseCodec(card.side, codecRow)
        }

        Label {
            text: qsTr("Controls")
            font.pointSize: 12
            opacity: 0.7
            Layout.topMargin: 4
        }

        Flow {
            Layout.fillWidth: true
            spacing: 8

            Repeater {
                id: chipRepeater
                model: SplitScreenManager.devices
                delegate: SplitScreenDeviceChip {
                    view: card.view
                    device: modelData
                    visible: modelData.side === card.side
                }
            }

            Label {
                visible: card.view.countOnSide(card.side) === 0
                text: qsTr("None yet: press %1 on a controller").arg(card.side === 0 ? "L1" : "R1")
                font.pointSize: 11
                opacity: 0.6
                height: 40
                verticalAlignment: Text.AlignVCenter
            }
        }
    }
}
