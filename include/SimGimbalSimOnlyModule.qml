pragma ComponentBehavior: Bound
import QtQuick
import Lidar.UI
import Lidar.TaskUI
import QtQuick.Controls

// 末端页面独持具体型号后端，在这里连接业务、图窗与控制分区。
ModulePage {
    id: root
    readonly property string kind: "device"
    readonly property QtObject family: internals.device // 云台族基不是 QObject，交出设备对象本身
    sections: [positioningSection, modelControlSection]
    function worldHistory(begin, end) { return angles ? angles.worldHistory(begin, end) : undefined }
    property real panSpeed: internals.controlParameters.panSpeedDefault
    property real tiltSpeed: internals.controlParameters.tiltSpeedDefault
    mainPages: [Page {
        title: qsTr("角度")
        contentItem: GimbalCharts {
            id: angles
            device: internals.device
            configuration: internals.device.chartParameters().configuration
        }
    }]
    readonly property Section positioningSection: GimbalSection {
        device: internals.device
        settings: root
        panMin: internals.positioningParameters.panMin
        panMax: internals.positioningParameters.panMax
        tiltMin: internals.positioningParameters.tiltMin
        tiltMax: internals.positioningParameters.tiltMax
    }
    readonly property Section modelControlSection: SimGimbalControl {
        settings: root
        parameters: internals.controlParameters
    }
    objectName: "SimGimbalSimOnlyModule"
    readonly property string name: String(internals.device.displayName)
    readonly property string subtitle: String(internals.device.subtitle)
    // 借用公共只读资源接口（即设备对象本身），不另存状态。
    readonly property var deviceState: internals.device

    // 配置加载完成后再连接，后端仍只由所属官邸调用。
    function open(): bool { return internals.device.open() }
    function applyConfiguration(value): bool {
        panSpeed = value.panSpeedDegS
        tiltSpeed = value.tiltSpeedDegS
        return internals.device.setMounting(value.mounting.azimuthDeg,
            value.mounting.elevationDeg, value.mounting.rollDeg)
    }
    function configuration() {
        const pose = internals.device.mounting
        return { mounting: { azimuthDeg: pose.azimuth, elevationDeg: pose.elevation, rollDeg: pose.roll },
            panSpeedDegS: panSpeed, tiltSpeedDegS: tiltSpeed }
    }
    signal configurationChanged()
    onPanSpeedChanged: configurationChanged()
    onTiltSpeedChanged: configurationChanged()
    Connections {
        target: internals.device
        function onMountingChanged(mounting): void { root.configurationChanged() }
    }

    QtObject {
        id: internals
        readonly property var positioningParameters: device.positioningParameters()
        readonly property SimGimbalDevice device: root.SimGimbalDevice
        readonly property var controlParameters: device.controlParameters()
    }
    Connections {
        target: internals.device
        function onLogMessage(text): void { root.logMessage(text) }
    }
}
