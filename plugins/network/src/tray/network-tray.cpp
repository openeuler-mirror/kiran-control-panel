/**
 * Copyright (c) 2022 KylinSec Co., Ltd.
 * kiran-control-panel is licensed under Mulan PSL v2.
 * You can use this software according to the terms and conditions of the Mulan PSL v2.
 * You may obtain a copy of Mulan PSL v2 at:
 *          http://license.coscl.org.cn/MulanPSL2
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
 * EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
 * MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
 * See the Mulan PSL v2 for more details.
 *
 * Author:     luoqing <luoqing@kylinsec.com.cn>
 */

#include "network-tray.h"
#include <qt5-log-i.h>
#include <style-palette.h>
#include <NetworkManagerQt/Settings>
#include <QApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>
#include <QX11Info>
#include "config.h"
#include "logging-category.h"
#include "status-notification.h"
#include "status-notifier-manager.h"
#include "tray-page.h"
#include "utils.h"
#include "wired-tray-widget.h"
#include "wireless-tray-widget.h"
#include "prefs.h"

using namespace NetworkManager;

#define STATUS_NOTIFIER_MANAGER "org.kde.StatusNotifierManager"
#define STATUS_NOTIFIER_MANAGER_OBJECT_NAME "/StatusNotifierManager"
#define MAX_WAIT_COUNTS 10
#define MAX_HEIGHT 868

NetworkTray::NetworkTray(QWidget *parent)
    : KiranRoundedTrayPopup(parent, Qt::Window | Qt::FramelessWindowHint),
      m_wiredTrayPage(nullptr),
      m_wirelessTrayPage(nullptr),
      m_unavailableWidget(nullptr)
{
    // 由于Qt::Tool类型窗口需要设置父窗口，否则窗口管理器会告警。
    // 因此采用Qt::Window类型并保留 X11 工具窗类型,将其排除在任务栏或分页器之外。仅对X11平台生效。
    setAttribute(Qt::WA_X11NetWmWindowTypeUtility);

    init();
}

NetworkTray::~NetworkTray()
{
    m_statusNotifierManager->deleteLater();
}

bool NetworkTray::event(QEvent *event)
{
    if (event->type() == QEvent::WindowDeactivate && isVisible())
    {
        // 设备下拉框、菜单等子弹出窗打开时，不关闭主弹窗
        if (QApplication::activePopupWidget() ||
            QApplication::activeModalWidget())
        {
            return KiranRoundedTrayPopup::event(event);
        }

        // 窗口失活时关闭弹窗。
        hide();
    }

    return KiranRoundedTrayPopup::event(event);
}

void NetworkTray::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape)
    {
        event->accept();
        hide();
        return;
    }

    KiranRoundedTrayPopup::keyPressEvent(event);
}

void NetworkTray::init()
{
    m_prefs = Network::Prefs::instance();
    m_statusNotifierManager = new StatusNotifierManagerInterface(STATUS_NOTIFIER_MANAGER,
                                                                 STATUS_NOTIFIER_MANAGER_OBJECT_NAME,
                                                                 QDBusConnection::sessionBus(),
                                                                 this);

    initTcpSocket();
    initUI();
    initMenu();
    initConnect();

    // XXX:现将widget移到屏幕外，防止第一次显示页面，由于没指定位置而闪现在左上角，之后统一修改页面显示逻辑
    this->move(-1000, -1000);

    // 跟踪所有设备的状态变化
    const Device::List deviceList = networkInterfaces();
    for (Device::Ptr dev : deviceList)
    {
        auto type = dev->type();

        if (type != Device::Ethernet && type != Device::Wifi)
        {
            continue;
        }

        connect(dev.data(), &Device::stateChanged, this, &NetworkTray::handleDeviceStateChanged, Qt::UniqueConnection);

        auto wiredDevice = qobject_cast<NetworkManager::WiredDevice *>(dev.data());
        if (wiredDevice)
        {
            connect(wiredDevice, &WiredDevice::carrierChanged, this, &NetworkTray::handleCarrierChanged, Qt::UniqueConnection);
        }
    }
}

void NetworkTray::initUI()
{
    initTrayPage();
    initTrayIcon();
}

void NetworkTray::initConnect()
{
    connect(m_systemTray, &QSystemTrayIcon::activated, this, &NetworkTray::handleTrayClicked);

    // TODO:优化deviceAdded的逻辑
    //  需要等待一段时间，Device::List networkInterfaces() 来不及更新
    connect(notifier(), &Notifier::deviceAdded, this, [this](const QString &uni)
            {
                m_addDevicePath = uni;
                Device::Ptr device = findNetworkInterface(m_addDevicePath);
                if(device.isNull())
                {
                    KLOG_DEBUG(qLcNetwork) << "this device interface is not found";
                    return;
                }
                if(device->isValid())
                {
                    handleDeviceAdded(m_addDevicePath);
                }
                else
                {
                    KLOG_INFO(qLcNetwork) << "this device interface is invalid!";
                    m_Timer.start();
                    KLOG_INFO(qLcNetwork) << "wait counts:" << m_waitCounts;
                } });

    m_Timer.setInterval(500);
    m_Timer.setSingleShot(true);
    m_waitCounts = 1;
    connect(&m_Timer, &QTimer::timeout, this, [this]()
            {
                Device::Ptr device = findNetworkInterface(m_addDevicePath);
                if(device.isNull())
                {
                    KLOG_DEBUG(qLcNetwork) << "this device interface is not found";
                    return ;
                }
                if(device->isValid())
                {
                    handleDeviceAdded(m_addDevicePath);
                    m_Timer.stop();
                }
                else
                {
                    KLOG_INFO(qLcNetwork) << "this device interface is not ready";
                    m_Timer.start();
                }
                m_waitCounts++;
                if(m_waitCounts > MAX_WAIT_COUNTS)
                {
                    KLOG_INFO(qLcNetwork) << "This device is not currently managed by NetworkManager";
                    m_Timer.stop();
                } });

    connect(notifier(), &Notifier::deviceRemoved, this, &NetworkTray::handleDeviceRemoved);

    connect(notifier(), &Notifier::statusChanged, this, &NetworkTray::handleNetworkManagerStatusChanged);

    connect(notifier(), &Notifier::primaryConnectionChanged, this, &NetworkTray::handlePrimaryConnectionChanged);

    connect(notifier(), &Notifier::wirelessEnabledChanged, this, &NetworkTray::handleWirelessEnabledChanged, Qt::UniqueConnection);

    // 无线网络如果一下消失多个网络，短时间会触发多次SizeHint变更的信号
    m_wirelessTimer.setInterval(10);
    m_wirelessTimer.setSingleShot(true);
    connect(&m_wirelessTimer, &QTimer::timeout, this, [this]()
            { handleAdjustedTraySize(m_wirelessTraySizeHint); });

    connect(Kiran::StylePalette::instance(), &Kiran::StylePalette::themeChanged, this, &NetworkTray::handleThemeChanged);
}

void NetworkTray::initTrayIcon()
{
    m_systemTray = new QSystemTrayIcon();
    updateTrayIcon();
    KLOG_DEBUG(qLcNetwork) << " NetworkManager::status():" << NetworkManager::status();
    m_systemTray->show();
}

void NetworkTray::initMenu()
{
    m_menu = new QMenu(this);
    m_networkSetting = new QAction(tr("Network settings"));

    m_menu->addAction(m_networkSetting);
    getTrayGeometry();
    m_menu->sizeHint();
    //    m_menu->exec();
    //    m_menu->popup(QPoint(500,500));
    m_systemTray->setContextMenu(m_menu);
    connect(m_networkSetting, &QAction::triggered, this, &NetworkTray::handleNetworkSettingClicked);
}

// 初始化条件：设备存在且被管理
void NetworkTray::initTrayPage()
{
    KLOG_DEBUG(qLcNetwork) << "init Tray Page";
    m_wiredDeviceList = NetworkUtils::getAvailableDeviceList(Device::Ethernet);
    m_wirelessDeviceList = NetworkUtils::getAvailableDeviceList(Device::Wifi);

    int wiredCount = m_wiredDeviceList.count();
    int wirelessCount = m_wirelessDeviceList.count();

    QWidget *widget = new QWidget(this);
    widget->setContentsMargins(0, 0, 0, 0);
    m_verticalLayout = new QVBoxLayout(widget);
    if (wiredCount == 0 && wirelessCount == 0)
    {
        if (m_unavailableWidget == nullptr)
        {
            initUnavailableWidget();
            m_verticalLayout->addWidget(m_unavailableWidget);
        }
    }
    else
    {
        if (wiredCount != 0)
        {
            m_wiredTrayPage = new TrayPage(m_wiredDeviceList, this);
            m_verticalLayout->addWidget(m_wiredTrayPage);
            connect(m_wiredTrayPage, &TrayPage::sizeChanged, this, &NetworkTray::handleAdjustedTraySize, Qt::UniqueConnection);
        }
        if (wirelessCount != 0)
        {
            m_wirelessTrayPage = new TrayPage(m_wirelessDeviceList, this);
            m_verticalLayout->addWidget(m_wirelessTrayPage);

            connect(m_wirelessTrayPage, &TrayPage::sizeChanged, this, [this](QSize sizeHint)
                    {
                        m_wirelessTraySizeHint = sizeHint;
                        m_wirelessTimer.start(); });
        }
    }
    m_verticalLayout->setMargin(0);
    m_verticalLayout->setSpacing(0);
    m_verticalLayout->setSizeConstraint(QLayout::SetMinAndMaxSize);

    setContentWidget(widget);
    setMaximumHeight(MAX_HEIGHT);
}

void NetworkTray::initUnavailableWidget()
{
    m_unavailableWidget = new QWidget(this);
    m_unavailableWidget->setFixedSize(QSize(240, 50));

    QLabel *icon = new QLabel(m_unavailableWidget);
    QLabel *text = new QLabel(m_unavailableWidget);
    QHBoxLayout *hLayout = new QHBoxLayout(m_unavailableWidget);

    QPixmap pixmap = NetworkUtils::trayIconColorSwitch(":/kcp-network-images/wired-disconnected.svg");
    icon->setPixmap(pixmap);
    text->setText(tr("Network unavailable"));
    hLayout->addWidget(icon);
    hLayout->addWidget(text);
    hLayout->setSpacing(10);
    hLayout->setContentsMargins(10, 0, 0, 0);
    hLayout->addStretch();
}

// Note:点击托盘显示页面的同时,让所有无线设备扫描一次网络
void NetworkTray::handleTrayClicked(QSystemTrayIcon::ActivationReason reason)
{
    switch (reason)
    {
    case QSystemTrayIcon::Trigger:
        showOrHideTrayPage();
        break;
    default:
        break;
    }

    for (auto device : m_wirelessDeviceList)
    {
        WirelessDevice::Ptr wirelessDevice = qobject_cast<WirelessDevice *>(device);
        QDBusPendingReply<> replyRequestScan = wirelessDevice->requestScan();

        replyRequestScan.waitForFinished();
        if (replyRequestScan.isError())
        {
            KLOG_DEBUG(qLcNetwork) << "wireless Device name:" << wirelessDevice->interfaceName() << " requestScan error:" << replyRequestScan.error();
        }
        else
        {
            KLOG_DEBUG(qLcNetwork) << "wireless Device name:" << wirelessDevice->interfaceName() << " requestScan reply:" << replyRequestScan.reply();
        }
    }
}

void NetworkTray::handleNetworkSettingClicked()
{
    QProcess process(this);
    QStringList arguments;
    arguments << "-c"
              << "network";
    process.startDetached("kiran-control-panel", arguments);
}

void NetworkTray::showOrHideTrayPage()
{
    if (this->isVisible())
    {
        this->hide();
        return;
    }

    setTrayPagePos();
    // XXX:托盘界面在不可见的情况，不方便去修改size和位置，暂时先显示后在调整大小和位置
    // this->setFixedSize(258, 258);
    this->show();
    // Qt XCB 发送 _NET_ACTIVE_WINDOW 时使用 QX11Info::appTime() 作为时间戳；
    // 不主动刷新时可能携带旧时间戳，窗口管理器会判定时间戳落后并打印告警。
    QX11Info::setAppTime(QX11Info::getTimestamp());
    this->raise();
    // 让弹窗成为 X 输入焦点，Onboard 的 XTEST 按键才能进入密码框
    this->activateWindow();

    QTimer::singleShot(50, this, [this]()
                       {
                                    /**
                                     * 1、当同时存在有线和无线网络托盘页面时，使用adjustSize已经能够得到较好的伸缩效果
                                     * 2、当有线或无线只有其一时，最小sizeHint height为50,但adjustSize调整的window尺寸最小为（200,100）
                                     *    此时则指定页面size大小
                                     */
                                    //TODO:需要继续优化界面伸缩
                                    if(m_wiredTrayPage && m_wirelessTrayPage)
                                        adjustSize();
                                    else
                                    {
                                        this->resize(this->sizeHint());
                                    }
                                setTrayPagePos(); });
}

void NetworkTray::setTrayPagePos()
{
    int pageHeight = this->size().height();
    int pageWidth = this->size().width();

    getTrayGeometry();
    // 抵消KiranRoundedTrayPopup的margin
    const int offset = this->getMargin();
    int showPosY;
    // 托盘程序在顶端
    if (m_yTray == 0)
    {
        showPosY = m_heightTray - offset;
    }
    else
    {
        // 托盘程序在底部
        showPosY = m_yTray - pageHeight + offset;
    }
    this->move(m_xTray - pageWidth / 2, showPosY);
}

void NetworkTray::getTrayGeometry()
{
    // 名称待修改
    QDBusPendingReply<QString> getGeometry = m_statusNotifierManager->GetGeometry("~04-network");
    KLOG_DEBUG(qLcNetwork) << "getGeometry.value():" << getGeometry.value();

    QJsonParseError jsonParseError;
    QJsonDocument doc = QJsonDocument::fromJson(getGeometry.value().toLatin1(), &jsonParseError);

    if (doc.isNull() || !doc.isObject() || jsonParseError.error != QJsonParseError::NoError)
    {
        return;
    }

    double height, width, x, y = 0;

    QJsonObject object = doc.object();
    height = object.value("height").toDouble();
    width = object.value("width").toDouble();
    x = object.value("x").toDouble();
    y = object.value("y").toDouble();

    m_heightTray = static_cast<int>(height);
    m_widthTray = static_cast<int>(width);
    m_xTray = static_cast<int>(x);
    m_yTray = static_cast<int>(y);
}

// NOTE:不再跟随NetworkManager的status而显示托盘图标 (#29441)
void NetworkTray::updateTrayIcon()
{
    KLOG_DEBUG(qLcNetwork) << "update tray icon";
    auto status = NetworkManager::status();

    // 将ConnectedLinkLocal，ConnectedSiteOnly，Connected三种状态标识为连接
    // 后续根据CheckInternetConnectivity，在做状态细分
    if (status < NetworkManager::Status::ConnectedLinkLocal)
    {
        setTrayIcon(DISCONNECTED);
        return;
    }

    if (!NetworkUtils::isExistedActivatedDevice())
    {
        setTrayIcon(DISCONNECTED);
        return;
    }

#define SET_TRAY_ICON_AND_CHECK_CONNECTIVITY_AND_RETURN(state) \
    if (state != UNKNOWN)                                      \
    {                                                          \
        setTrayIcon(state);                                    \
        checkInternetConnectivity();                           \
        return;                                                \
    }

    NetworkState state = UNKNOWN;

    // 判断主连接类型，托盘网络图标以主连接类型为准
    // NetworkManager::primaryConnectionType() 更新不及时，暂时不用
    ActiveConnection::Ptr primaryConn = primaryConnection();
    if (primaryConn.isNull())
    {
        /**
         * NOTE:
         * 注意特殊情况，如果当网络状态为已连接，但是没有主连接，则遍历所有已激活的连接，
         * 按有线优先于无线的原则，如果存在激活的有线连接，则显示有线网络图标;其次显示无线网络图标
         * 如果既不是有线也不是无线，则显示有线网络图标
         */
        ActiveConnection::List list = activeConnections();
        ConnectionSettings::ConnectionType wantConnectionTypes[] =
            {ConnectionSettings::ConnectionType::Wired,
             ConnectionSettings::ConnectionType::Wireless};

        for (auto wantConnectionType : wantConnectionTypes)
        {
            for (auto activeConn : list)
            {
                if (activeConn->type() == wantConnectionType)
                {
                    primaryConn = activeConn;
                    break;
                }
            }
            if (!primaryConn.isNull())
            {
                break;
            }
        }
    }

    if( primaryConn.isNull() )
    {
        KLOG_INFO(qLcNetwork) << "no primary or active connection found";
        setTrayIcon(DISCONNECTED);
        return;
    }

    if (primaryConn->type() == ConnectionSettings::Wireless)
    {
        state = WIRELESS_CONNECTED_BUT_NOT_ACCESS_INTERNET;
    }
    else
    {
        state = WIRED_CONNECTED_BUT_NOT_ACCESS_INTERNET;
    }

    /**
     * CYSR定制需求(#36646)
     * 根据有线网口物理连接状态设置托盘图标
     * 若有线网口物理连接状态都为未检测到连接时，则托盘图标为无网络
     */
    if (m_prefs->getCheckWiredCarrier())
    {
        bool hasCarrier = false;
        auto devices = NetworkManager::networkInterfaces();
        for (auto device : devices)
        {
            if( device->state() == Device::Unmanaged )
            {
                continue;
            }

            if (device->type() == NetworkManager::Device::Ethernet && qobject_cast<NetworkManager::WiredDevice *>(device))
            {
                auto wiredDevice = qobject_cast<NetworkManager::WiredDevice *>(device);
                if (wiredDevice->carrier())
                {
                    hasCarrier = true;
                    break;
                }
            }
        }
        if (!hasCarrier)
        {
            setTrayIcon(DISCONNECTED);
            return;
        }
    }
    SET_TRAY_ICON_AND_CHECK_CONNECTIVITY_AND_RETURN(state);

    // 最后如果既不是有线也不是无线，则显示有线网络图标
    if (state == UNKNOWN)
    {
        state = WIRED_CONNECTED_BUT_NOT_ACCESS_INTERNET;
    }
    SET_TRAY_ICON_AND_CHECK_CONNECTIVITY_AND_RETURN(state);
}

void NetworkTray::setTrayIcon(NetworkState state)
{
    QMap<NetworkState, NetworkStateInfo> stateInfoMap = {
        {WIRED_CONNECTED,
         {":/kcp-network-images/wired-connection.svg", tr("Network connected")}},
        {WIRED_CONNECTED_BUT_NOT_ACCESS_INTERNET,
         {":/kcp-network-images/wired-error.svg", tr("The network is connected, but you cannot access the Internet")}},
        {WIRELESS_CONNECTED,
         {":/kcp-network-images/wireless-4.svg", tr("Network connected")}},
        {WIRELESS_CONNECTED_BUT_NOT_ACCESS_INTERNET,
         {":/kcp-network-images/wired-error.svg", tr("The network is connected, but you cannot access the Internet")}},
        {DISCONNECTED,
         {":/kcp-network-images/wired-disconnected.svg", tr("Network not connected")}}};

    auto stateInfo = stateInfoMap.value(state);
    setTrayIcon(stateInfo.iconPath, stateInfo.description);
}

void NetworkTray::setTrayIcon(const QString &iconPath, const QString &toolTip)
{
    QIcon icon;
    icon.addPixmap(NetworkUtils::trayIconColorSwitch(iconPath));
    icon.addPixmap(NetworkUtils::trayIconColorSwitch(iconPath, 64));
    m_systemTray->setIcon(icon);
    m_systemTray->setToolTip(toolTip);
}

// 重新获取device、初始化，刷新
// XXX:可以优化
void NetworkTray::handleDeviceAdded(const QString &devicePath)
{
    KLOG_DEBUG(qLcNetwork) << "Device Added:" << devicePath;
    Device::Ptr device = findNetworkInterface(devicePath);
    auto state = device->state();
    auto type = device->type();

    if (type == Device::Ethernet ||
        type == Device::Wifi)
    {
        if (state != Device::Unmanaged &&
            state != Device::Unavailable &&
            state != Device::UnknownState)
        {
            if (type == Device::Ethernet)
            {
                reloadWiredTrayPage();
            }
            else if (type == Device::Wifi)
            {
                reloadWirelessTrayPage();
            }
        }
        connect(device.data(), &Device::stateChanged, this, &NetworkTray::handleDeviceStateChanged, Qt::UniqueConnection);

        auto wiredDevice = qobject_cast<NetworkManager::WiredDevice *>(device.data());
        if (wiredDevice)
        {
            connect(wiredDevice, &WiredDevice::carrierChanged, this, &NetworkTray::handleCarrierChanged, Qt::UniqueConnection);
        }
    }
}

// XXX:当device被移除时，由于设备对象可能已经被删除，所以并不能通过findNetworkInterface(path)找到该设备接口，进而知道被删除的设备类型
void NetworkTray::handleDeviceRemoved(const QString &devicePath)
{
    KLOG_DEBUG(qLcNetwork) << "Device Removed :" << devicePath;
    if (m_wiredTrayPage != nullptr)
    {
        if (m_wiredTrayPage->devicePathList().contains(devicePath))
            reloadWiredTrayPage();
    }

    if (m_wirelessTrayPage != nullptr)
    {
        if (m_wirelessTrayPage->devicePathList().contains(devicePath))
            reloadWirelessTrayPage();
    }
}

// 处理Unmanaged和Unavailable的情况
// 一般来说使用deviceAdded/Removed信号即可，但是当出现Unavailable状态变化时，并没有发出deviceAdded/Removed信号
// Unmanaged状态的设备加入/删除时，会发出deviceAdded/Removed信号
void NetworkTray::handleDeviceStateChanged(NetworkManager::Device::State newstate,
                                           NetworkManager::Device::State oldstate,
                                           NetworkManager::Device::StateChangeReason reason)
{
    Device *device = qobject_cast<Device *>(sender());
    auto deviceType = device->type();
    KLOG_DEBUG() << "Device interfaceName:" << device->interfaceName()
                 << "newstate:" << newstate
                 << "oldstate:" << oldstate
                 << "reason:" << reason;

    QSet<Device::State> unavailableStates = {
        Device::Unavailable,
        Device::Unmanaged,
        Device::UnknownState};

    // 设备变为可用
    if (unavailableStates.contains(oldstate) &&
        !unavailableStates.contains(newstate))
    {
        if (deviceType == Device::Ethernet)
        {
            reloadWiredTrayPage();
            StatusNotification::generalNotify(tr("Wired network card: %1 available").arg(device->interfaceName()));
        }
        else if (deviceType == Device::Wifi)
        {
            reloadWirelessTrayPage();
            StatusNotification::generalNotify(tr("Wireless network card: %1 available").arg(device->interfaceName()));
        }

        if (m_wiredTrayPage == nullptr && m_wirelessTrayPage == nullptr)
        {
            return;
        }

        if (m_unavailableWidget == nullptr)
        {
            return;
        }

        m_verticalLayout->removeWidget(m_unavailableWidget);
        m_unavailableWidget->deleteLater();
        m_unavailableWidget = nullptr;
        KLOG_DEBUG(qLcNetwork) << "remove unavailable widget";
        return;
    }

    // 非休眠的情况下，从可用状态到不可用状态通知
    if (!unavailableStates.contains(oldstate) &&
        unavailableStates.contains(newstate) &&
        reason != Device::SleepingReason)
    {
        // 设备变为不可用时，如果无线和有线均不可用则显示网络不可用的提示
        KLOG_DEBUG(qLcNetwork) << "device is unavailable";
        if ((NetworkUtils::getAvailableDeviceList(Device::Ethernet).count() == 0) &&
            (NetworkUtils::getAvailableDeviceList(Device::Wifi).count() == 0))
        {
            UnavailableTrayPage();
            StatusNotification::generalNotify(tr("Network unavailable"));
            return;
        }

        if (deviceType == Device::Ethernet)
        {
            StatusNotification::generalNotify(tr("Wired network card: %1 unavailable").arg(device->interfaceName()));
            reloadWiredTrayPage();
        }
        else if (deviceType == Device::Wifi)
        {
            StatusNotification::generalNotify(tr("Wireless network card: %1 unavailable").arg(device->interfaceName()));
            reloadWirelessTrayPage();
        }
        return;
    }

    Device::State needUpdateIconStates[] = {
        Device::State::Activated,
        Device::State::Disconnected,
        Device::State::Unavailable};

    if (std::find(std::begin(needUpdateIconStates), std::end(needUpdateIconStates), newstate) != std::end(needUpdateIconStates) && oldstate != newstate)
    {
        updateTrayIcon();
        return;
    }
}

void NetworkTray::handleCarrierChanged()
{
    if (m_prefs->getCheckWiredCarrier())
    {
        updateTrayIcon();
    }
}

void NetworkTray::handleDeviceManagedChanged()
{
}

// TODO:托盘对不可用状态进行提示
/**
 * XXX:由于在禁用和开启wifi时，并没有发出Wireless设备的deviceRemoved和deviceAdded信号
 * 并且当WirelessEnabledChanged信号发送时，device state 还处在unavailbel 不可用状态，需要处理
 */
void NetworkTray::handleWirelessEnabledChanged(bool enable)
{
    KLOG_DEBUG(qLcNetwork) << " Wireless Enabled Changed:" << enable;

    if (m_wirelessTrayPage != nullptr)
    {
        m_verticalLayout->removeWidget(m_wirelessTrayPage);
        delete m_wirelessTrayPage;
        m_wirelessTrayPage = nullptr;
    }
    m_wirelessDeviceList.clear();

    if (enable)
    {
        // networkInterfaces() 是否及时更新，需验证
        const Device::List deviceList = networkInterfaces();
        for (Device::Ptr dev : deviceList)
        {
            KLOG_DEBUG(qLcNetwork) << "dev->interfaceName():" << dev->interfaceName();
            KLOG_DEBUG(qLcNetwork) << "dev->state():" << dev->state();
            KLOG_DEBUG(qLcNetwork) << "dev->isValid():" << dev->isValid();

            if ((dev->state() == Device::Unmanaged) || (dev->state() == Device::UnknownState))
                continue;

            if (dev->type() == Device::Wifi)
            {
                // Note:此时WirelessDevice状态还处在Unavailable，但还是将该设备加载
                if (dev->state() == Device::Unavailable)
                {
                }
                m_wirelessDeviceList << dev;
            }
        }

        if (m_wirelessDeviceList.count() != 0)
        {
            m_wirelessTrayPage = new TrayPage(m_wirelessDeviceList, this);
            m_verticalLayout->insertWidget(-1, m_wirelessTrayPage);
            m_verticalLayout->setMargin(0);
            update();
        }
    }
}

void NetworkTray::handleNetworkManagerStatusChanged(NetworkManager::Status status)
{
    KLOG_DEBUG(qLcNetwork) << "network status changed: " << status;
    updateTrayIcon();
}

void NetworkTray::handlePrimaryConnectionChanged(const QString &uni)
{
    KLOG_DEBUG(qLcNetwork) << "primary connection changed: " << uni;
    updateTrayIcon();
}

void NetworkTray::UnavailableTrayPage()
{
    if (m_wiredTrayPage != nullptr)
    {
        m_verticalLayout->removeWidget(m_wiredTrayPage);
        delete m_wiredTrayPage;
        m_wiredTrayPage = nullptr;
    }

    if (m_wirelessTrayPage != nullptr)
    {
        m_verticalLayout->removeWidget(m_wirelessTrayPage);
        delete m_wirelessTrayPage;
        m_wirelessTrayPage = nullptr;
    }

    if (m_unavailableWidget != nullptr)
    {
        return;
    }
    initUnavailableWidget();
    m_verticalLayout->addWidget(m_unavailableWidget);
    KLOG_DEBUG(qLcNetwork) << "add unavailable widget";
}

void NetworkTray::reloadWiredTrayPage()
{
    KLOG_DEBUG(qLcNetwork) << "reloadWiredTrayPage";
    if (m_wiredTrayPage != nullptr)
    {
        m_verticalLayout->removeWidget(m_wiredTrayPage);
        delete m_wiredTrayPage;
        m_wiredTrayPage = nullptr;
    }

    m_wiredDeviceList.clear();
    m_wiredDeviceList = NetworkUtils::getAvailableDeviceList(Device::Ethernet);
    if (m_wiredDeviceList.count() != 0)
    {
        if (m_unavailableWidget)
        {
            m_verticalLayout->removeWidget(m_unavailableWidget);
            m_unavailableWidget->deleteLater();
            m_unavailableWidget = nullptr;
        }

        m_wiredTrayPage = new TrayPage(m_wiredDeviceList, this);
        m_verticalLayout->insertWidget(0, m_wiredTrayPage);
        m_verticalLayout->setMargin(0);
        connect(m_wiredTrayPage, &TrayPage::sizeChanged, this, &NetworkTray::handleAdjustedTraySize, Qt::UniqueConnection);
        update();
    }
}

void NetworkTray::reloadWirelessTrayPage()
{
    KLOG_DEBUG(qLcNetwork) << "reloadWirelessTrayPage";
    if (m_wirelessTrayPage != nullptr)
    {
        m_verticalLayout->removeWidget(m_wirelessTrayPage);
        delete m_wirelessTrayPage;
        m_wirelessTrayPage = nullptr;
    }

    m_wirelessDeviceList.clear();
    m_wirelessDeviceList = NetworkUtils::getAvailableDeviceList(Device::Wifi);
    if (m_wirelessDeviceList.count() != 0)
    {
        if (m_unavailableWidget)
        {
            m_verticalLayout->removeWidget(m_unavailableWidget);
            m_unavailableWidget->deleteLater();
            m_unavailableWidget = nullptr;
        }

        m_wirelessTrayPage = new TrayPage(m_wirelessDeviceList, this);
        m_verticalLayout->insertWidget(-1, m_wirelessTrayPage);
        m_verticalLayout->setMargin(0);

        connect(m_wirelessTrayPage, &TrayPage::sizeChanged, this, [this](QSize sizeHint)
                {
                    m_wirelessTraySizeHint = sizeHint;
                    m_wirelessTimer.start(); });
        update();
    }
}

// TODO:修改，重构
#define OFFSET_MARGIN 18
void NetworkTray::handleAdjustedTraySize(QSize sizeHint)
{
    // this->sizeHint() 更新不及时，需要等一段时间
    QTimer::singleShot(100, this, [=]()
                       {
                            if(m_wiredTrayPage && m_wirelessTrayPage)
                                adjustSize();
                            else
                            {
                                // KLOG_DEBUG(qLcNetwork) << "resize before this->size():" << this->size();
                                QSize newSize(this->sizeHint().width(),sizeHint.height() + OFFSET_MARGIN);
                                // KLOG_DEBUG(qLcNetwork) << "newSize:" << newSize;
                                this->resize(newSize);
                                KLOG_DEBUG(qLcNetwork) << "handleAdjustedTraySize";
                                // this->setFixedSize(newSize);
                                // KLOG_DEBUG(qLcNetwork) << "resize after this->size():" << this->size();
                            }
                            setTrayPagePos(); });
}

void NetworkTray::handleThemeChanged(Kiran::PaletteType paletteType)
{
    updateTrayIcon();
}

void NetworkTray::initTcpSocket()
{
    m_tcpClient = new QTcpSocket(this);
    connect(m_tcpClient, &QTcpSocket::connected, this, &NetworkTray::internetConnected);
#if (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0))
    connect(m_tcpClient, &QAbstractSocket::errorOccurred, this, &NetworkTray::internetError);
#else
    connect(m_tcpClient, QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error), this, &NetworkTray::internetError);
#endif
}

void NetworkTray::checkInternetConnectivity()
{
    if (!m_prefs->getCheckConnectivity())
    {
        internetConnected();
        return;
    }

    // NetworkManager::connectivity() 不准确，使用checkConnectivity
    QDBusPendingReply<uint> reply = NetworkManager::checkConnectivity();
    reply.waitForFinished();
    uint result = reply.value();
    if (result != NetworkManager::Connectivity::Full)
    {
        return;
    }

    if (m_tcpClient->state() != QAbstractSocket::UnconnectedState)
    {
        m_tcpClient->abort();
    }
    m_tcpClient->connectToHost(m_prefs->getConnectivityAddress(),
                               m_prefs->getConnectivityPort());
}

void NetworkTray::internetConnected()
{
    KLOG_DEBUG(qLcNetwork) << "Connectivity check pass";
    NetworkState state;
    ActiveConnection::Ptr primaryActiveConnection = primaryConnection();
    if (!primaryActiveConnection.isNull())
    {
        if (primaryActiveConnection->type() == ConnectionSettings::Wireless)
        {
            state = WIRELESS_CONNECTED;
        }
        else
        {
            state = WIRED_CONNECTED;
        }
    }
    else
    {
        state = WIRED_CONNECTED;
    }
    setTrayIcon(state);

    m_tcpClient->abort();
}

void NetworkTray::internetError(QAbstractSocket::SocketError socketError)
{
    KLOG_INFO(qLcNetwork) << "Connectivity check fail: " << socketError;
    NetworkState state;
    if (primaryConnectionType() == ConnectionSettings::Wireless)
    {
        state = WIRELESS_CONNECTED_BUT_NOT_ACCESS_INTERNET;
    }
    else
    {
        state = WIRED_CONNECTED_BUT_NOT_ACCESS_INTERNET;
    }
    setTrayIcon(state);

    m_tcpClient->abort();
}
