import QtQuick 2.9
import QtQuick.Controls 2.2
import QtTest 1.2
import SdlGamepadKeyNavigation 1.0
import SplitScreenManager 1.0
import "../../../app/gui" as Gui

Item {
    ApplicationWindow {
        id: window
        visible: true
        width: 1000
        height: 700
        header: ToolBar {
            id: toolBar
        }
        StackView {
            id: stackView
            anchors.fill: parent
            initialItem: Gui.SplitScreenView {
                id: view
            }
        }
        function goBack() {
        }
    }
    TestCase {
        name: "SplitScreenHandoff"
        function test_launchPreservesAssignments() {
            var pads = [
                {
                    id: "pad1",
                    name: "Pad 1"
                },
                {
                    id: "pad2",
                    name: "Pad 2"
                }
            ];
            SdlGamepadKeyNavigation.connected = pads;
            SdlGamepadKeyNavigation.gamepadsChanged();
            compare(SplitScreenManager.devices.length, 2);
            compare(view.sideBitrate(0), 400000);
            compare(view.sideBitrate(1), 400000);
            compare(view.limitedSideBitrate(0), 350000);
            compare(view.limitedSideBitrate(1), 350000);
            view.startSession();
            verify(!SdlGamepadKeyNavigation.enabled);
            // A gamepad disappears during the stream. After the handoff, the setup
            // screen must show the real devices available for the next session.
            SdlGamepadKeyNavigation.connected = [pads[1]];
            tryCompare(SplitScreenManager, "starts", 1);
            compare(SplitScreenManager.startedDevices.length, 2);
            compare(SplitScreenManager.startedDevices[0].id, "pad1");
            compare(SplitScreenManager.startedDevices[0].side, 0);
            compare(SplitScreenManager.startedDevices[1].id, "pad2");
            compare(SplitScreenManager.startedDevices[1].side, 1);
            compare(SplitScreenManager.startedProfile, "profile1");
            compare(SplitScreenManager.startedCodecs, ["HEVC", "AV1"]);
            verify(SdlGamepadKeyNavigation.enabled);
            compare(SplitScreenManager.devices.length, 1);
            compare(SplitScreenManager.devices[0].id, "pad2");
            view.startSession();
            tryCompare(SplitScreenManager, "starts", 2);
            compare(SplitScreenManager.startedDevices.length, 1);
            compare(SplitScreenManager.startedDevices[0].id, "pad2");
            compare(SplitScreenManager.startedDevices[0].side, 1);
        }
    }
}
