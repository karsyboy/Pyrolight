pragma Singleton
import QtQuick 2.9

QtObject {
    property bool enabled: true
    property var connected: []
    signal gamepadsChanged
    signal shoulderPressed(string id, int direction)
    function gamepads() {
        return enabled ? connected : [];
    }
    function disable() {
        enabled = false;
        gamepadsChanged();
    }
    function enable() {
        enabled = true;
        gamepadsChanged();
    }
    function setUiNavMode(mode) {
    }
    function identifyGamepad(id) {
    }
}
