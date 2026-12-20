pragma Singleton
import QtQuick 2.9

QtObject {
    property int layout: 0
    property var devices: []
    property var startedDevices: []
    property string startedProfile: ""
    property var startedCodecs: []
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
                name: "Host 1",
                linkMbps: 1000
            },
            {
                id: "host2",
                name: "Host 2",
                linkMbps: 1000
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
    function lastProfile() {
        return "profile1";
    }
    function codecs() {
        return [{ id: "HEVC", name: "HEVC" }, { id: "AV1", name: "AV1" }];
    }
    function lastCodec(side) {
        return side === 0 ? "HEVC" : "AV1";
    }
    function profileVideoSettings(profile, layout) {
        return {
            width: 1920, height: 1080, fps: 60, codec: "HEVC",
            combinedKbps: 800000, automatic: false,
            sideWidth: 960, sideHeight: 1080,
            firstKbps: 400000, secondKbps: 400000
        };
    }
    function limitedBitrateKbps(requested, linkMbps) {
        return linkMbps > 0 ? Math.min(requested, linkMbps * 350) : requested;
    }
    function validate(firstHost, firstApp, secondHost, secondApp) {
        return "";
    }
    function start(manager, window, profile, firstHost, firstApp, firstCodec, secondHost, secondApp, secondCodec) {
        startedDevices = devices.slice();
        startedProfile = profile;
        startedCodecs = [firstCodec, secondCodec];
        starts++;
        return "";
    }
}
