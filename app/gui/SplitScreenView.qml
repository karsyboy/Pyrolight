import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.11

import ComputerManager 1.0
import SdlGamepadKeyNavigation 1.0
import SplitScreenManager 1.0
import SystemProperties 1.0

// Split screen setup: first assign gamepads (and keyboard and mouse) to the
// two sides, then choose a PC and app for each side.
Flickable {
    id: splitScreenView
    objectName: qsTr("Split screen")

    // 0: assign inputs, 1: choose PCs
    property int step: 0
    property bool active: false
    property var hosts: []
    property var appsBySide: [[], []]
    readonly property bool vertical: SplitScreenManager.layout === 0

    contentWidth: width
    contentHeight: content.implicitHeight + 40
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    focus: true

    ScrollBar.vertical: ScrollBar {}

    function enterStep(newStep) {
        if (step === 0 && active) {
            SplitScreenManager.endAssignment()
            SdlGamepadKeyNavigation.enable()
        }
        step = newStep
        errorLabel.text = ""
        if (step === 0) {
            // Gamepads move themselves between sides; Qt navigation would
            // turn the same presses into focus changes
            SdlGamepadKeyNavigation.disable()
            SplitScreenManager.beginAssignment()
            keyboardMouseFocus.forceActiveFocus()
        }
        else {
            hosts = SplitScreenManager.hosts(ComputerManager)
            for (var side = 0; side < 2; side++) {
                var combo = side === 0 ? firstHostCombo : secondHostCombo
                var last = SplitScreenManager.lastHost(side)
                var index = -1
                for (var i = 0; i < hosts.length; i++) {
                    if (hosts[i].uuid === last) {
                        index = i
                    }
                }
                if (index < 0 && hosts.length > side) {
                    index = side
                }
                combo.currentIndex = index
                refreshApps(side)
            }
            firstHostCombo.forceActiveFocus()
        }
    }

    // A QML function, so labels rebind when the layout changes
    function sideLabel(side) {
        if (vertical) {
            return side === 0 ? qsTr("Left") : qsTr("Right")
        }
        return side === 0 ? qsTr("Top") : qsTr("Bottom")
    }

    function hostUuid(side) {
        var combo = side === 0 ? firstHostCombo : secondHostCombo
        return combo.currentIndex >= 0 && combo.currentIndex < hosts.length ? hosts[combo.currentIndex].uuid : ""
    }

    function appId(side) {
        var combo = side === 0 ? firstAppCombo : secondAppCombo
        var apps = appsBySide[side]
        return combo.currentIndex >= 0 && combo.currentIndex < apps.length ? apps[combo.currentIndex].id : 0
    }

    function refreshApps(side) {
        var apps = SplitScreenManager.apps(ComputerManager, hostUuid(side))
        var copy = appsBySide.slice()
        copy[side] = apps
        appsBySide = copy

        var combo = side === 0 ? firstAppCombo : secondAppCombo
        var last = SplitScreenManager.lastApp(side)
        var index = apps.length > 0 ? 0 : -1
        for (var i = 0; i < apps.length; i++) {
            if (apps[i].id === last) {
                index = i
            }
        }
        combo.currentIndex = index
    }

    function inputsOf(side) {
        var names = []
        var devices = SplitScreenManager.devices
        for (var i = 0; i < devices.length; i++) {
            if (devices[i].side === side) {
                names.push(devices[i].name)
            }
        }
        return names.length > 0 ? names.join(", ") : qsTr("No controls (view only)")
    }

    function startSession() {
        var error = SplitScreenManager.validate(hostUuid(0), appId(0), hostUuid(1), appId(1))
        if (error) {
            errorLabel.text = error
            return
        }
        errorLabel.text = ""

        // The SDL window needs SDL video to itself, and the children need the
        // gamepads to themselves
        SystemProperties.waitForAsyncLoad()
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
                                                 hostUuid(0), appId(0), hostUuid(1), appId(1))
            window.visible = true
            toolBar.visible = true
            SdlGamepadKeyNavigation.enable()
            if (error) {
                errorDialog.text = error
                errorDialog.open()
            }
        }
    }

    StackView.onActivated: {
        active = true
        enterStep(0)
    }

    StackView.onDeactivating: {
        if (step === 0) {
            SplitScreenManager.endAssignment()
            SdlGamepadKeyNavigation.enable()
        }
        active = false
    }

    Connections {
        target: SplitScreenManager
        function onGamepadAccept() {
            if (splitScreenView.active && splitScreenView.step === 0) {
                enterStep(1)
            }
        }
        function onGamepadBack() {
            if (splitScreenView.active && splitScreenView.step === 0) {
                goBack()
            }
        }
    }

    ColumnLayout {
        id: content
        x: 20
        y: 20
        width: splitScreenView.width - 40
        spacing: 16

        Label {
            text: step === 0 ? qsTr("Step 1 of 2: assign controls") : qsTr("Step 2 of 2: choose a PC for each side")
            font.pointSize: 18
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        // Step 1: layout and input assignment
        RowLayout {
            visible: step === 0
            spacing: 10

            Label {
                text: qsTr("Layout:")
                font.pointSize: 12
            }

            RadioButton {
                id: verticalButton
                text: qsTr("Side by side")
                checked: splitScreenView.vertical
                onClicked: SplitScreenManager.layout = 0
                KeyNavigation.right: horizontalButton
                KeyNavigation.down: keyboardMouseFocus
            }

            RadioButton {
                id: horizontalButton
                text: qsTr("Top and bottom")
                checked: !splitScreenView.vertical
                onClicked: SplitScreenManager.layout = 1
                KeyNavigation.left: verticalButton
                KeyNavigation.down: keyboardMouseFocus
            }
        }

        Label {
            visible: step === 0
            text: (splitScreenView.vertical ?
                       qsTr("Press left or right on a controller's d-pad to move it to the side it will control.") :
                       qsTr("Press up or down on a controller's d-pad to move it to the side it will control.")) +
                  " " + qsTr("Use the arrow buttons or keys to move the keyboard and mouse. Press A or Next when everyone is ready.") +
                  "\n" + qsTr("Each side streams at %1.").arg(SplitScreenManager.sideResolution)
            font.pointSize: 12
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        // Three zones: first side, unassigned, second side. They run left to
        // right for a side-by-side split and top to bottom otherwise, so a
        // d-pad press moves a controller the way it looks.
        GridLayout {
            id: board
            visible: step === 0
            flow: splitScreenView.vertical ? GridLayout.LeftToRight : GridLayout.TopToBottom
            columns: splitScreenView.vertical ? 3 : 1
            rows: splitScreenView.vertical ? 1 : 3
            columnSpacing: 10
            rowSpacing: 10
            Layout.fillWidth: true

            Repeater {
                model: [0, -1, 1]

                delegate: Rectangle {
                    property int zoneSide: modelData

                    color: zoneSide === -1 ? "#20ffffff" : "#33C43E0C"
                    radius: 6
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.minimumHeight: splitScreenView.vertical ? 140 : 80
                    implicitHeight: zoneColumn.implicitHeight + 20

                    Column {
                        id: zoneColumn
                        x: 10
                        y: 10
                        width: parent.width - 20
                        spacing: 8

                        Label {
                            text: zoneSide === -1 ? qsTr("Not assigned") : splitScreenView.sideLabel(zoneSide)
                            font.pointSize: 14
                            font.bold: true
                        }

                        Repeater {
                            model: SplitScreenManager.devices

                            delegate: Rectangle {
                                visible: modelData.side === zoneSide
                                width: zoneColumn.width
                                height: visible ? 44 : 0
                                radius: 4
                                color: modelData.keyboardMouse && keyboardMouseFocus.activeFocus ? "#C43E0C" : "#40000000"
                                border.color: "#80ffffff"
                                border.width: 1

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4

                                    ToolButton {
                                        text: splitScreenView.vertical ? "◀" : "▲"
                                        enabled: modelData.side !== 0
                                        focusPolicy: Qt.NoFocus
                                        onClicked: SplitScreenManager.moveDevice(modelData.id, -1)
                                    }

                                    Label {
                                        text: modelData.name
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignHCenter
                                        font.pointSize: 12
                                        Layout.fillWidth: true
                                    }

                                    ToolButton {
                                        text: splitScreenView.vertical ? "▶" : "▼"
                                        enabled: modelData.side !== 1
                                        focusPolicy: Qt.NoFocus
                                        onClicked: SplitScreenManager.moveDevice(modelData.id, 1)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Keyboard focus target that moves the keyboard and mouse
        Item {
            id: keyboardMouseFocus
            visible: step === 0
            focus: step === 0
            Layout.preferredHeight: 0
            Layout.preferredWidth: 0

            Keys.onLeftPressed: if (splitScreenView.vertical) SplitScreenManager.moveDevice("keyboard-mouse", -1)
            Keys.onRightPressed: if (splitScreenView.vertical) SplitScreenManager.moveDevice("keyboard-mouse", 1)
            Keys.onUpPressed: {
                if (splitScreenView.vertical) verticalButton.forceActiveFocus()
                else SplitScreenManager.moveDevice("keyboard-mouse", -1)
            }
            Keys.onDownPressed: {
                if (splitScreenView.vertical) nextButton.forceActiveFocus()
                else SplitScreenManager.moveDevice("keyboard-mouse", 1)
            }
            Keys.onReturnPressed: enterStep(1)
            Keys.onEnterPressed: enterStep(1)
            KeyNavigation.tab: nextButton
        }

        Button {
            id: nextButton
            visible: step === 0
            text: qsTr("Next")
            highlighted: true
            onClicked: enterStep(1)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            KeyNavigation.up: keyboardMouseFocus
        }

        // Step 2: a PC and an app for each side
        GridLayout {
            visible: step === 1
            columns: splitScreenView.vertical ? 2 : 1
            columnSpacing: 20
            rowSpacing: 20
            Layout.fillWidth: true

            SideGroup {
                id: firstGroup
                side: 0
                downTarget: secondGroup.hostCombo
            }

            SideGroup {
                id: secondGroup
                side: 1
                downTarget: startButton
            }
        }

        Label {
            id: errorLabel
            visible: text !== ""
            color: "#ff8a65"
            font.pointSize: 12
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        Label {
            visible: step === 1
            text: qsTr("Each player ends their own stream with Start+Select+L1+R1. Ctrl+Alt+Shift+Q ends both.")
            font.pointSize: 11
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        RowLayout {
            visible: step === 1
            spacing: 10

            Button {
                id: backButton
                text: qsTr("Back")
                onClicked: enterStep(0)
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.right: startButton
            }

            Button {
                id: startButton
                text: qsTr("Start")
                highlighted: true
                onClicked: startSession()
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.left: backButton
            }
        }
    }

    readonly property var firstHostCombo: firstGroup.hostCombo
    readonly property var secondHostCombo: secondGroup.hostCombo
    readonly property var firstAppCombo: firstGroup.appCombo
    readonly property var secondAppCombo: secondGroup.appCombo

    component SideGroup: GroupBox {
        property int side
        property Item downTarget
        property alias hostCombo: hostCombo
        property alias appCombo: appCombo

        title: splitScreenView.sideLabel(side)
        Layout.fillWidth: true
        Layout.preferredWidth: 1

        ColumnLayout {
            anchors.fill: parent
            spacing: 8

            Label {
                text: qsTr("PC")
                font.pointSize: 12
            }

            ComboBox {
                id: hostCombo
                model: splitScreenView.hosts
                textRole: "name"
                Layout.fillWidth: true
                onActivated: splitScreenView.refreshApps(side)
                KeyNavigation.down: appCombo
            }

            Label {
                text: qsTr("App")
                font.pointSize: 12
            }

            ComboBox {
                id: appCombo
                model: splitScreenView.appsBySide[side]
                textRole: "name"
                Layout.fillWidth: true
                KeyNavigation.up: hostCombo
                KeyNavigation.down: downTarget
            }

            Label {
                text: qsTr("Controls: %1").arg(splitScreenView.inputsOf(side))
                font.pointSize: 11
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
    }

    ErrorMessageDialog {
        id: errorDialog
    }
}
