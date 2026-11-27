#include <QGuiApplication>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QQmlListReference>
#include <QtQml/QQmlExtensionPlugin>
#include <QDebug>
#include <memory>
#include <QPointer>
#include <QElapsedTimer>
#include <QThread>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>
#include "DeviceBase.h"
#include "GMBFamily/GMBDevice.h"
#include "SimGimbalDevice.h"
Q_IMPORT_QML_PLUGIN(LidarUIPlugin)
Q_IMPORT_QML_PLUGIN(LidarChartsPlugin)
Q_IMPORT_QML_PLUGIN(LidarTaskUIPlugin)
Q_IMPORT_QML_PLUGIN(LidarSimGimbalDevicePlugin)

static void require(bool condition, const char *message)
{
    if (!condition) { qCritical("%s", message); std::exit(1); }
}
static bool until(const auto &ready)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 3000) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return ready();
}

static void speedDraft(QObject &page, SimGimbalDevice &device)
{
    QObject *control = page.property("modelControlSection").value<QObject *>();
    require(control != nullptr, "missing speed controls");
    require(device.metaObject()->indexOfMethod("setSpeeds(double,double)") < 0, "live speed setter remains exposed");
    const auto edit = [&](bool pan, double value) {
        require(QMetaObject::invokeMethod(control, "commitSpeed", Q_ARG(bool, pan), Q_ARG(double, value)), "speed edit failed");
        require(page.property(pan ? "panSpeed" : "tiltSpeed").toDouble() == value, "draft was not updated");
    };
    edit(true, 10);
    edit(false, 20);
    require(!device.paramsFor(PanTiltModel(90, 45), {}, NAN, 1.0)
        && !device.paramsFor(PanTiltModel(90, 45), {}, 1.0, INFINITY), "nonfinite speeds accepted");
    const auto bounded = std::dynamic_pointer_cast<GMBModelParameters<SimGimbalCollector>>(device.paramsFor(PanTiltModel(90, 45), {}, -1.0, std::numeric_limits<double>::max()));
    require(bounded && bounded->panSpeed == SimGimbalConfig::speedStep
        && bounded->tiltSpeed == SimGimbalConfig::speedMax, "speed bounds changed");
    const auto request = std::dynamic_pointer_cast<GMBModelParameters<SimGimbalCollector>>(device.paramsFor(PanTiltModel(90, 45), {}, 12.34, 23.46));
    require(bool(request), "speed request rejected");
    const SimGimbalCollector collector(*request);
    const auto commands = collector.buildStart();
    require(commands.size() == 1, "position and speeds must share one command");
    const auto &bytes = commands.front();
    const auto expectedCommand = SimGimbalWire::decode<SimGimbalWire::Command>(std::span<const unsigned char>(bytes.data(), bytes.size()));
    require(expectedCommand && expectedCommand->kind == SimGimbalWire::Command::GoTo && expectedCommand->pan == 90 && expectedCommand->tilt == 45
        && std::abs(expectedCommand->limits.panSpeedDps - 12.3) < 1e-12
        && std::abs(expectedCommand->limits.tiltSpeedDps - 23.5) < 1e-12, "position lost normalized speeds");
    struct Sample { RxTime at; double pan, tilt; };
    std::vector<Sample> samples;
    const auto connection = QObject::connect(&device, &SimGimbalDevice::anglesReady, &device,
        [&](RxTime at, double pan, double tilt, double, double) { samples.push_back({at, pan, tilt}); });
    require(device.open() && until([&] { return device.isOpen() && samples.size() >= 3; }), "device did not open/report");
    require(samples.back().pan == 0 && samples.back().tilt == 0, "draft edit or connection moved the device");
    require(device.issueGoTo(180, 80, page.property("panSpeed").toDouble(), page.property("tiltSpeed").toDouble()), "first position rejected");
    require(until([&] { return samples.back().pan > 1; }), "first position did not move");
    const auto lock = std::make_shared<DeviceLock>("task");
    require(device.tryLock(lock), "could not occupy moving device");
    const auto first = samples.back();
    edit(true, 90);
    edit(false, 100);
    require(!device.issueGoTo(180, 80, 90, 100), "manual position bypassed task lock");
    require(until([&] { return samples.back().at - first.at >= std::chrono::milliseconds(200); }), "missing samples after edit");
    const auto rate = [](const Sample &a, const Sample &b, double pan, double tilt) {
        const double elapsed = std::chrono::duration<double>(b.at - a.at).count();
        return std::abs((b.pan - a.pan) / elapsed - pan) < 2
            && std::abs((b.tilt - a.tilt) / elapsed - tilt) < 2;
    };
    require(rate(first, samples.back(), 10, 20), "draft edit or rejected command changed active speeds");
    const SimGimbalCollector retry(collector.parameters);
    const auto currentCommands = collector.buildStart();
    const auto retryCommands = retry.buildStart();
    const auto current = SimGimbalWire::decode<SimGimbalWire::Command>(std::span<const unsigned char>(currentCommands.front().data(), currentCommands.front().size()));
    const auto retried = SimGimbalWire::decode<SimGimbalWire::Command>(std::span<const unsigned char>(retryCommands.front().data(), retryCommands.front().size()));
    require(current && retried && current->kind == retried->kind && current->pan == retried->pan
        && current->tilt == retried->tilt && current->limits.panSpeedDps == retried->limits.panSpeedDps
        && current->limits.tiltSpeedDps == retried->limits.tiltSpeedDps
        && current->pan == expectedCommand->pan && current->tilt == expectedCommand->tilt
        && current->limits.panSpeedDps == expectedCommand->limits.panSpeedDps
        && current->limits.tiltSpeedDps == expectedCommand->limits.tiltSpeedDps,
        "new draft changed the request or retry command");
    device.releaseLock(lock);
    require(device.issueGoTo(180, 80, page.property("panSpeed").toDouble(), page.property("tiltSpeed").toDouble()), "next position rejected");
    const auto previousCount = samples.size();
    require(until([&] { return samples.size() >= previousCount + 3; }), "next position did not report");
    const auto next = samples.back();
    require(until([&] { return samples.back().at - next.at >= std::chrono::milliseconds(200); }), "missing next position samples");
    require(rate(next, samples.back(), 90, 100), "next position did not apply the new draft");
    device.close();
    require(device.open() && until([&] { return device.isOpen() && samples.back().pan == 0 && samples.back().tilt == 0; }), "reopen retained old motion");
    device.close();
    QObject::disconnect(connection);
}
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQmlEngine engine;
    bool warned = false;
    QObject::connect(&engine, &QQmlEngine::warnings, &engine, [&](const auto &) { warned = true; });
    for (const bool simOnly : {false, true}) {
        QQmlComponent component(&engine);
        component.setData(simOnly ? "import Lidar.SimGimbal\nSimGimbalSimOnlyModule {}" : "import Lidar.SimGimbal\nSimGimbalModule {  }", QUrl());
        std::unique_ptr<QObject> page(component.create());
        if (!page) { qCritical() << component.errors(); return 1; }
        const QQmlListReference charts(page.get(), "mainPages");
        const QQmlListReference sections(page.get(), "sections");
        if (charts.count() < 1 || sections.count() < 1) return 2;
        if (page->property("name").toString().isEmpty()) return 3;
        if (simOnly) {
            if (sections.count() != 2) return 7;
            if (page->metaObject()->indexOfProperty("save") >= 0 ||
                page->metaObject()->indexOfProperty("saveDir") >= 0 ||
                page->metaObject()->indexOfProperty("pickedCards") >= 0) return 8;
        }

        QObject *backend = nullptr;
        int backends = 0;
        for (auto *child : page->children()) {
            if (QByteArray(child->metaObject()->className()) == "SimGimbalDevice") {
                backend = child;
                ++backends;
            }
        }
        if (backends != 1 || backend->parent() != page.get()) return 5;
        // 设备与云台族是同一个对象：family 即后端本身，可交叉转换到纯 C++ 族基。
        if (page->property("family").value<QObject *>() != backend || !dynamic_cast<GMBFamily *>(backend)) return 7;
        auto *device = dynamic_cast<SimGimbalDevice *>(backend);
        if (!device) return 9;
        speedDraft(*page, *device);
        const QPointer<QObject> lifetime(backend);
        app.processEvents();
        page.reset();
        if (lifetime) return 6;
    }
    return warned ? 4 : 0;
}
