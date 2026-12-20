pragma Singleton
import QtQuick 2.9

QtObject {
    property int layout: 0
    property var devices: []
    property var startedDevices: []
    property var startedProfiles: []
    property int starts: 0
    function setGamepads(gamepads) {
        devices = gamepads.map(function (gamepad) {
            return {
                id: gamepad.id,
                name: gamepad.name,
                keyboardMouse: false,
                side: gamepad.id === "pad1" ? 0 : 1
            };
        });
    }
    function hosts(manager) {
        return [
            {
                id: "host1",
                name: "Host 1"
            },
            {
                id: "host2",
                name: "Host 2"
            }
        ];
    }
    function apps(manager, host) {
        return [
            {
                id: 1,
                name: "App"
            }
        ];
    }
    function profiles() {
        return [
            {
                id: "profile1",
                name: "Profile 1"
            },
            {
                id: "profile2",
                name: "Profile 2"
            }
        ];
    }
    function lastHost(side) {
        return "host" + (side + 1);
    }
    function lastApp(side) {
        return 1;
    }
    function lastProfile(side) {
        return "profile" + (side + 1);
    }
    function profileBitrate(profile, layout) {
        return {
            kbps: profile === "profile1" ? 24000 : 35000,
            automatic: profile === "profile1"
        };
    }
    function profileSummary(profile, layout) {
        return "960x1080";
    }
    function validate(firstHost, firstApp, secondHost, secondApp) {
        return "";
    }
    function start(manager, window, firstHost, firstApp, firstProfile, secondHost, secondApp, secondProfile) {
        startedDevices = devices.slice();
        startedProfiles = [firstProfile, secondProfile];
        starts++;
        return "";
    }
}
