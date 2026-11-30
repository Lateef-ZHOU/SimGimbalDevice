#pragma once
#include "ObjectPolicy.h"
#include <string>
#include <format>
#include <QtQml/qqmlregistration.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <QString>
#include <QUrl>
#include <QVariantMap>

#include "GMBFamily/GimbalModel.h"  // PanTiltModel
#include "GMBFamily/GMBDevice.h"            // 云台族两层
#include "SimGimbalRunSide.h" // 宪法 + 词汇
#include <SimGimbalHandle.h>   // 连接机制：虚拟电机

// ============================================================
// SimGimbalDevice —— 虚拟云台的官邸：和真云台一样薄
//
// C++ 族层组织采集流水线，本类提供型号判据和配置；QML 族层组织页面。连接 = 给虚拟电机上电
// （起始位形 + 节拍；没有外部对象，连接分区只有连接 / 断开两个按钮）。**主线上不出生即起**（2026-10-15 用户定：
// 虚拟设备不一定用，默认起会白占资源）；精简分支的自动连接由该分支装配根决定。
// 速度草稿由 QML 官邸持有，定位与任务启动按值交入；本层校验并随目标一起成帧。
// 电机在句柄线程保留本次运动的生效限速，Collector 及重试不回读界面设置。
// ============================================================
// Qt 元对象末端：Handle、Device 与云台族共用这一个 QObject；析构首句先停收包再拆派生状态。
class SimGimbalDevice final
#ifdef Q_MOC_RUN
    : public SimGimbalHandle // 元对象基类：唯一 QObject 来自 Handle，模板层不加 Q_OBJECT。
#else
    : public GMBDevice<SimGimbalHandle, SimGimbalCollector>
#endif
{
    Q_OBJECT
    Q_PROPERTY(std::string displayName MEMBER displayName CONSTANT)
    Q_PROPERTY(std::string subtitle MEMBER subtitle CONSTANT)
    Q_PROPERTY(bool isOpen READ isOpen)
    Q_PROPERTY(QVariant holder READ qmlHolder)
    Q_PROPERTY(WorldModel mounting READ mounting NOTIFY mountingChanged)
    Q_PROPERTY(bool slipRing READ hasSlipRing CONSTANT)
    QML_ELEMENT
    QML_ATTACHED(SimGimbalDevice)
    QML_UNCREATABLE("由对应 QML 官邸创建和拥有")
public:
    static SimGimbalDevice *qmlAttachedProperties(QObject *owner) { return new SimGimbalDevice(owner); }
    Q_INVOKABLE QVariantMap controlParameters() const
    {
        return {{"panSpeedDefault", SimGimbalConfig::panSpeedDefault},
                {"tiltSpeedDefault", SimGimbalConfig::tiltSpeedDefault},
                {"speedStep", SimGimbalConfig::speedStep}, {"speedMax", SimGimbalConfig::speedMax}};
    }

    Q_INVOKABLE QVariantMap positioningParameters() const
    {
        return {{"panMin", SimGimbalConfig::panMin}, {"panMax", SimGimbalConfig::panMax},
                 {"tiltMin", SimGimbalConfig::tiltMin}, {"tiltMax", SimGimbalConfig::tiltMax}};
    }

    Q_INVOKABLE [[nodiscard]] QVariantMap chartParameters() const
    {
        return {{"configuration", QVariantMap{
                     {"windowSeconds", std::chrono::duration<double>(SimGimbalConfig::angleChartWindow).count()},
                     {"historySeconds", std::chrono::duration<double>(SimGimbalConfig::angleHistoryWindow).count()},
                     {"intervalSeconds", std::chrono::duration<double>(SimGimbalConfig::uplinkInterval).count()}}}};
    }

    ~SimGimbalDevice() override { PreDestruction(); }

    explicit SimGimbalDevice(QObject *parent) : GMBDevice("转台·仿真", "双轴", parent)
    {
        setObjectName(QStringLiteral("SimGimbal")); // ASCII 标识：落盘会话目录名用
    }
    [[nodiscard]] bool hasSlipRing() const noexcept final { return true; }

    // 预览与启动共用同一请求构造判据；构造失败时由本型号记录具体原因。
    Q_INVOKABLE bool paramsFor(const double pan, const double tilt, const int settleSec,
        const double panSpeed, const double tiltSpeed) const
    {
        return bool(paramsFor(PanTiltModel(pan, tilt), std::chrono::seconds(settleSec), panSpeed, tiltSpeed));
    }

    // 型号判据（任务预验、造斗与定位共用）：目标与两轴速度按值保存在请求中。
    [[nodiscard]] std::shared_ptr<GMBCollector> paramsFor(const PanTiltModel &target, const std::chrono::milliseconds hold,
        const double panSpeed, const double tiltSpeed) const override
    {
        if (!SimGimbalVocab::withinTravel(target.pan(), target.tilt()))
        {
            Q_EMIT this->logMessage(std::format("目标转台角（水平 {:.2f}°，俯仰 {:.2f}°）超出行程，未下发", target.pan(), target.tilt()));
            return {};
        }
        const auto limits = speedLimits(panSpeed, tiltSpeed);
        if (!limits)
            return {};
        return this->parametersForModel(target, hold, limits->panSpeedDps, limits->tiltSpeedDps);
    }

Q_SIGNALS:
    void lockChanged(HandleCore::ResourcePhase phase) override;
    void mountingChanged(const WorldModel &mounting) override;
    void anglesReady(RxTime at, double pan, double tilt, double azimuth, double elevation) override;

public:
    using GMBDevice::setMounting;
public Q_SLOTS:
    // 连接只启动回报；每次定位携带该次运动的速度，不在连接阶段下发草稿。
    bool open()
    {
        if (!SimGimbalHandle::open(SimGimbalParams{.startPan = 0.0, .startTilt = 0.0, .tick = SimGimbalConfig::uplinkInterval}))
        {
            Q_EMIT this->logMessage("虚拟转台已在运行");
            return false;
        }
        return true;
    }
    void close() { SimGimbalHandle::close(); }
    bool issueGoTo(const double pan, const double tilt, const double panSpeed, const double tiltSpeed)
    {
        return GMBDevice::issueGoTo(pan, tilt, panSpeed, tiltSpeed);
    }
    bool setMounting(const double azimuth, const double elevation, const double roll)
    {
        return GMBDevice::setMounting(WorldModel(azimuth, elevation, roll), {});
    }
    bool issueStop() { return GMBDevice::issueStop(); }

private:
    // 设备页显式停止直发运动时使用本型号的停机命令。
    [[nodiscard]] std::vector<std::vector<unsigned char>> stopCommands() const final { return SimGimbalVocab::stopOf(); }

    void PreDestruction() noexcept final
    {
        static_assert(FinalLifecycleLayer<SimGimbalDevice, decltype(&SimGimbalDevice::PreDestruction),
                                          HandleBase, DeviceBase>);
        GMBDevice::PreDestruction();
    }

    // 定位速度先钳制再量化，避免有限但极大输入在除以步距时溢出。
    [[nodiscard]] std::optional<MotionLimits> speedLimits(const double pan, const double tilt) const
    {
        if (!std::isfinite(pan) || !std::isfinite(tilt))
        {
            Q_EMIT this->logMessage("虚拟转台速度必须是有限数值，未提交");
            return std::nullopt;
        }
        const auto normalize = [](const double value) {
            constexpr double step = SimGimbalConfig::speedStep;
            return std::round(std::clamp(value, step, SimGimbalConfig::speedMax) / step) * step;
        };
        return MotionLimits{normalize(pan), normalize(tilt)};
    }

    // [worker] 一张回报 → 实测位形。不是本线协议的字节：不回显、不喂斗。
    [[nodiscard]] std::optional<PanTiltModel> decodeStream(std::span<const unsigned char> raw) override
    {
        const auto r = SimGimbalWire::decode<SimGimbalWire::Report>(raw);
        if (!r)
            return std::nullopt;
        return PanTiltModel(r->pan, r->tilt);
    }

};
