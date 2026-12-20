import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.11

import ComputerManager 1.0
import SdlGamepadKeyNavigation 1.0
import SplitScreenManager 1.0
import SystemProperties 1.0

// Split screen setup on one screen. A highlight moves over a grid of
// controls with the d-pad, left stick or arrow keys; A (Enter) chooses, B
// (Escape) goes back, Start or Y starts. L1/R1 on a controller moves that
// controller to the first or second side; choosing a control's chip cycles
// its side, so one person can assign every control.
FocusScope {
    id: splitView
    objectName: qsTr("Split screen")
    focus: true

    readonly property bool vertical: SplitScreenManager.layout === 0

    property bool active: false
    property bool startingSession: false
    property var hosts: []
    property var profiles: []
    property var codecs: []
    property string sharedProfile: ""
    readonly property var videoSettings: SplitScreenManager.profileVideoSettings(sharedProfile, SplitScreenManager.layout)
    property var sideHost: ["", ""]
    property var sideApps: [[], []]
    property var sideApp: [0, 0]
    property var sideCodec: ["", ""]
    property string errorText: ""

    property Item currentItem: null
    // The highlighted chip's device: chips are recreated whenever a control
    // changes side, so the highlight finds its chip again by this
    property string currentDeviceId: ""

    function sideLabel(side) {
        if (vertical) {
            return side === 0 ? qsTr("Left") : qsTr("Right")
        }
        return side === 0 ? qsTr("Top") : qsTr("Bottom")
    }

    function findById(list, id) {
        for (var i = 0; i < list.length; i++) {
            if (list[i].id === id) {
                return list[i]
            }
        }
        return null
    }

    function nameOf(list, id, fallback) {
        var entry = findById(list, id)
        return entry ? entry.name : fallback
    }

    function countOnSide(side) {
        return SplitScreenManager.devices.filter(function(device) { return device.side === side }).length
    }

    function sideBitrate(side) {
        return (side === 0 ? videoSettings.firstKbps : videoSettings.secondKbps) || 0
    }

    function limitedSideBitrate(side) {
        var host = findById(hosts, sideHost[side])
        return SplitScreenManager.limitedBitrateKbps(sideBitrate(side), host ? host.linkMbps || 0 : 0)
    }

    function codecName(side) {
        return sideCodec[side] === "" ? (videoSettings.codec || qsTr("Profile codec")) :
                                         nameOf(codecs, sideCodec[side], qsTr("Automatic"))
    }

    function setSideValue(property, side, value) {
        var copy = splitView[property].slice()
        copy[side] = value
        splitView[property] = copy
    }

    // Choices are kept for next time as they are made
    function remember(side) {
        SplitScreenManager.rememberSide(side, sideHost[side], sideApp[side], sideCodec[side])
    }

    function refreshApps(side) {
        var apps = SplitScreenManager.apps(ComputerManager, sideHost[side])
        setSideValue("sideApps", side, apps)
        var last = SplitScreenManager.lastApp(side)
        setSideValue("sideApp", side, findById(apps, last) ? last : (apps.length > 0 ? apps[0].id : 0))
    }

    function refresh() {
        hosts = SplitScreenManager.hosts(ComputerManager)
        profiles = SplitScreenManager.profiles()
        codecs = SplitScreenManager.codecs()
        SplitScreenManager.setGamepads(SdlGamepadKeyNavigation.gamepads())

        var chosen = ["", ""]
        for (var side = 0; side < 2; side++) {
            var last = SplitScreenManager.lastHost(side)
            if (findById(hosts, last) && last !== chosen[0]) {
                chosen[side] = last
            }
            else {
                // Default to a PC the other side doesn't use
                for (var i = 0; i < hosts.length; i++) {
                    if (hosts[i].id !== chosen[0]) {
                        chosen[side] = hosts[i].id
                        break
                    }
                }
            }
        }
        sideHost = chosen
        refreshApps(0)
        refreshApps(1)
        sharedProfile = SplitScreenManager.lastProfile()
        sideCodec = [SplitScreenManager.lastCodec(0), SplitScreenManager.lastCodec(1)]
        errorText = ""
    }

    function choosePc(side, row) {
        var items = hosts.map(function(host) {
            return { id: host.id, name: host.name, detail: host.online ? "" : qsTr("Offline") }
        })
        picker.choose(qsTr("PC for the %1 side").arg(sideLabel(side).toLowerCase()), items, sideHost[side], row, function(id) {
            setSideValue("sideHost", side, id)
            refreshApps(side)
            remember(side)
        })
    }

    function chooseApp(side, row) {
        picker.choose(qsTr("App for the %1 side").arg(sideLabel(side).toLowerCase()), sideApps[side], sideApp[side], row, function(id) {
            setSideValue("sideApp", side, id)
            remember(side)
        })
    }

    function chooseProfile(row) {
        picker.choose(qsTr("Shared streaming profile"), profiles, sharedProfile, row, function(id) {
            sharedProfile = id
            SplitScreenManager.rememberProfile(id)
        })
    }

    function chooseCodec(side, row) {
        picker.choose(qsTr("Video codec for the %1 side").arg(sideLabel(side).toLowerCase()), codecs, sideCodec[side], row, function(id) {
            setSideValue("sideCodec", side, id)
            remember(side)
        })
    }

    // The highlight grid, top to bottom. Empty rows are skipped.
    function rows() {
        var result = [
            [layoutSideBySide, layoutTopBottom],
            [sharedProfileRow],
            [firstCard.pcRow, secondCard.pcRow],
            [firstCard.appRow, secondCard.appRow],
            [firstCard.codecRow, secondCard.codecRow],
            firstCard.chipItems().concat(secondCard.chipItems()),
            unassignedChips(),
            [backButton, startButton],
        ]
        return result.filter(function(row) { return row.length > 0 })
    }

    function unassignedChips() {
        var items = []
        for (var i = 0; i < unassignedRepeater.count; i++) {
            var item = unassignedRepeater.itemAt(i)
            if (item && item.visible) {
                items.push(item)
            }
        }
        return items
    }

    function centerX(item) {
        return item.mapToItem(splitView, item.width / 2, 0).x
    }

    function locate(grid) {
        for (var r = 0; r < grid.length; r++) {
            var c = grid[r].indexOf(currentItem)
            if (c >= 0) {
                return { row: r, col: c }
            }
        }
        return null
    }

    function move(dx, dy) {
        var grid = rows()
        var at = locate(grid)
        if (!at) {
            currentItem = firstCard.pcRow
            return
        }
        if (dx !== 0) {
            var col = at.col + dx
            if (col >= 0 && col < grid[at.row].length) {
                currentItem = grid[at.row][col]
            }
            return
        }
        var row = at.row + dy
        if (row < 0 || row >= grid.length) {
            return
        }
        // Stay in the same column of the screen where possible
        var x = centerX(currentItem)
        var best = grid[row][0]
        for (var i = 1; i < grid[row].length; i++) {
            if (Math.abs(centerX(grid[row][i]) - x) < Math.abs(centerX(best) - x)) {
                best = grid[row][i]
            }
        }
        currentItem = best
    }

    function ensureCurrentExists() {
        if (currentItem && locate(rows())) {
            return
        }
        // A chip that moved to another side: follow it there
        if (currentDeviceId !== "") {
            var chips = firstCard.chipItems().concat(secondCard.chipItems(), unassignedChips())
            for (var i = 0; i < chips.length; i++) {
                if (chips[i].device.id === currentDeviceId) {
                    currentItem = chips[i]
                    return
                }
            }
        }
        currentItem = firstCard.pcRow
    }

    onCurrentItemChanged: {
        // Keep the highlighted control in view
        if (!currentItem) {
            return
        }
        currentDeviceId = currentItem.device !== undefined ? currentItem.device.id : ""
        var y = currentItem.mapToItem(content, 0, 0).y
        if (y < flick.contentY) {
            flick.contentY = Math.max(0, y - 20)
        }
        else if (y + currentItem.height > flick.contentY + flick.height) {
            flick.contentY = Math.min(flick.contentHeight - flick.height, y + currentItem.height - flick.height + 20)
        }
    }

    function startSession() {
        if (startingSession) {
            return
        }
        var error = SplitScreenManager.validate(sideHost[0], sideApp[0], sideHost[1], sideApp[1])
        if (error) {
            errorText = error
            currentItem = startButton
            return
        }
        errorText = ""

        // The SDL window needs SDL video to itself, and the children need the
        // gamepads to themselves. Keep the assigned device list when disabling
        // navigation closes its controllers and emits gamepadsChanged.
        SystemProperties.waitForAsyncLoad()
        startingSession = true
        SdlGamepadKeyNavigation.disable()
        toolBar.visible = false
        window.visible = false
        startTimer.start()
    }

    Timer {
        id: startTimer
        interval: 100
        onTriggered: {
            var error = SplitScreenManager.start(ComputerManager, window,
                                                 sharedProfile,
                                                 sideHost[0], sideApp[0], sideCodec[0],
                                                 sideHost[1], sideApp[1], sideCodec[1])
            window.visible = true
            toolBar.visible = true
            SdlGamepadKeyNavigation.enable()
            startingSession = false
            SplitScreenManager.setGamepads(SdlGamepadKeyNavigation.gamepads())
            if (error) {
                errorDialog.text = error
                errorDialog.open()
            }
        }
    }

    StackView.onActivated: {
        active = true
        SdlGamepadKeyNavigation.setUiNavMode(false)
        refresh()
        ensureCurrentExists()
    }

    StackView.onDeactivating: {
        active = false
    }

    Connections {
        target: SdlGamepadKeyNavigation
        function onShoulderPressed(id, direction) {
            if (splitView.active && !splitView.startingSession && !picker.opened) {
                SplitScreenManager.moveDevice(id, direction)
                SdlGamepadKeyNavigation.identifyGamepad(id)
            }
        }
        function onGamepadsChanged() {
            if (splitView.active && !splitView.startingSession) {
                SplitScreenManager.setGamepads(SdlGamepadKeyNavigation.gamepads())
            }
        }
    }

    Connections {
        target: SplitScreenManager
        function onDevicesChanged() {
            // Chips move between rows; keep the highlight on a live control
            Qt.callLater(splitView.ensureCurrentExists)
        }
    }

    Keys.onPressed: function(event) {
        switch (event.key) {
        case Qt.Key_Up: move(0, -1); break
        case Qt.Key_Down: move(0, 1); break
        case Qt.Key_Left: move(-1, 0); break
        case Qt.Key_Right: move(1, 0); break
        case Qt.Key_Return:
        case Qt.Key_Enter:
        case Qt.Key_Space:
            if (currentItem) {
                currentItem.activated()
            }
            break
        case Qt.Key_Hangup:
            // Start or Y on a controller
            startSession()
            break
        default:
            // Escape and Back go to the StackView, which goes back
            return
        }
        event.accepted = true
    }

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: content.implicitHeight + 40
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: content
            x: 24
            y: 20
            width: flick.width - 48
            spacing: 18

            RowLayout {
                spacing: 12

                Label {
                    text: qsTr("Layout")
                    font.pointSize: 13
                    opacity: 0.7
                    Layout.rightMargin: 8
                }
                SplitScreenOptionButton {
                    id: layoutSideBySide
                    view: splitView
                    text: qsTr("Side by side")
                    selected: splitView.vertical
                    onActivated: SplitScreenManager.layout = 0
                }
                SplitScreenOptionButton {
                    id: layoutTopBottom
                    view: splitView
                    text: qsTr("Top and bottom")
                    selected: !splitView.vertical
                    onActivated: SplitScreenManager.layout = 1
                }
            }

            SplitScreenChoiceRow {
                id: sharedProfileRow
                view: splitView
                label: qsTr("Profile")
                value: splitView.nameOf(splitView.profiles, splitView.sharedProfile, qsTr("Choose a shared profile"))
                onActivated: splitView.chooseProfile(sharedProfileRow)
            }

            Label {
                visible: splitView.videoSettings.combinedKbps !== undefined
                text: qsTr("Combined: %1x%2 · %3 FPS · %4 Mbps video (%5)")
                        .arg(splitView.videoSettings.width).arg(splitView.videoSettings.height)
                        .arg(splitView.videoSettings.fps).arg(splitView.videoSettings.combinedKbps / 1000)
                        .arg(splitView.videoSettings.automatic ? qsTr("Auto, %1").arg(splitView.videoSettings.codec) : qsTr("Manual"))
                font.pointSize: 13
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            RowLayout {
                spacing: 20
                Layout.fillWidth: true

                SplitScreenSideCard {
                    id: firstCard
                    view: splitView
                    side: 0
                }
                SplitScreenSideCard {
                    id: secondCard
                    view: splitView
                    side: 1
                }
            }

            Label {
                visible: splitView.videoSettings.combinedKbps !== undefined
                readonly property int totalTarget: splitView.limitedSideBitrate(0) + splitView.limitedSideBitrate(1)
                text: totalTarget < splitView.videoSettings.combinedKbps
                      ? qsTr("Wired link limited total: %1 Mbps video (audio and network overhead extra)").arg(totalTarget / 1000)
                      : qsTr("Audio, FEC and network overhead are additional.")
                font.pointSize: 12
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            ColumnLayout {
                spacing: 8
                Layout.fillWidth: true

                Label {
                    text: qsTr("Not assigned")
                    font.pointSize: 12
                    opacity: 0.7
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8

                    Repeater {
                        id: unassignedRepeater
                        model: SplitScreenManager.devices
                        delegate: SplitScreenDeviceChip {
                            view: splitView
                            device: modelData
                            visible: modelData.side === -1
                        }
                    }

                    Label {
                        visible: splitView.countOnSide(-1) === 0
                        text: qsTr("Every control is assigned")
                        font.pointSize: 11
                        opacity: 0.6
                        height: 40
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            Label {
                visible: splitView.errorText !== ""
                text: splitView.errorText
                color: "#ff8a65"
                font.pointSize: 13
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            RowLayout {
                spacing: 12
                Layout.fillWidth: true

                SplitScreenOptionButton {
                    id: backButton
                    view: splitView
                    text: qsTr("Back")
                    onActivated: goBack()
                }
                SplitScreenOptionButton {
                    id: startButton
                    view: splitView
                    text: qsTr("Start split screen")
                    selected: true
                    onActivated: splitView.startSession()
                }
                Item {
                    Layout.fillWidth: true
                }
            }

            Label {
                text: qsTr("A: choose  ·  B: back  ·  L1 / R1 on a controller: move it to the %1 / %2 side  ·  Start: start")
                        .arg(splitView.sideLabel(0).toLowerCase()).arg(splitView.sideLabel(1).toLowerCase()) + "\n" +
                      qsTr("While streaming, each player ends their own stream with Start+Select+L1+R1; Ctrl+Alt+Shift+Q ends both.")
                font.pointSize: 11
                opacity: 0.6
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
    }

    // A list to choose from, for PCs, apps and profiles
    Popup {
        id: picker

        property var items: []
        property var callback: null
        property Item returnTo: null

        function choose(title, items, currentId, returnTo, callback) {
            pickerTitle.text = title
            picker.items = items
            picker.callback = callback
            picker.returnTo = returnTo
            var index = 0
            for (var i = 0; i < items.length; i++) {
                if (items[i].id === currentId) {
                    index = i
                }
            }
            pickerList.currentIndex = items.length > 0 ? index : -1
            open()
        }

        function accept(index) {
            var cb = callback
            var item = index >= 0 && index < items.length ? items[index] : null
            close()
            if (cb && item) {
                cb(item.id)
            }
        }

        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
        width: Math.min(splitView.width * 0.7, 640)
        height: Math.min(splitView.height * 0.8, pickerTitle.implicitHeight + Math.max(pickerList.contentHeight, 60) + 60)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        onOpened: pickerList.forceActiveFocus()
        onClosed: {
            splitView.forceActiveFocus()
            if (returnTo) {
                splitView.currentItem = returnTo
            }
        }

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                id: pickerTitle
                font.pointSize: 16
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            Label {
                visible: picker.items.length === 0
                text: qsTr("Nothing to choose from yet")
                font.pointSize: 13
                opacity: 0.7
            }

            ListView {
                id: pickerList
                model: picker.items
                clip: true
                focus: true
                keyNavigationEnabled: true
                highlightMoveDuration: 0
                Layout.fillWidth: true
                Layout.fillHeight: true

                ScrollBar.vertical: ScrollBar {}

                delegate: ItemDelegate {
                    width: pickerList.width
                    highlighted: ListView.isCurrentItem
                    text: modelData.detail ? modelData.name + "  ·  " + modelData.detail : modelData.name
                    font.pointSize: 14
                    onClicked: picker.accept(index)
                }

                Keys.onReturnPressed: picker.accept(currentIndex)
                Keys.onEnterPressed: picker.accept(currentIndex)
                Keys.onSpacePressed: picker.accept(currentIndex)
                // Start/Y and the sides mean nothing in the list
                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Hangup || event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
                        event.accepted = true
                    }
                }
            }
        }
    }

    ErrorMessageDialog {
        id: errorDialog
    }
}
