/**
 * Copyright (c) 2020 ~ 2021 KylinSec Co., Ltd.
 * kiran-control-panel is licensed under Mulan PSL v2.
 * You can use this software according to the terms and conditions of the Mulan PSL v2.
 * You may obtain a copy of Mulan PSL v2 at:
 *          http://license.coscl.org.cn/MulanPSL2
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
 * EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
 * MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
 * See the Mulan PSL v2 for more details.
 *
 * Author:     gaobo <gaobo@kylinsec.com.cn>
 */
#include "accounts-data-provider.h"
#include "account.h"
#include "logging-category.h"
#include "user-loader.h"

#include <kiran-system-daemon/accounts-i.h>
#include <qt5-log-i.h>
#include <unistd.h>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QList>
#include <QThread>

AccountsDataProvider::AccountsDataProvider(QObject *parent)
    : QObject(parent),
      m_accountsInterface(DBusWrapper::Account::interface())
{
    if (m_accountsInterface.isNull())
    {
        KLOG_ERROR(qLcGroup) << "create accounts service interface failed!";
        return;
    }

    connect(m_accountsInterface.data(), &AccountInterface::UserAdded,
            this, &AccountsDataProvider::handleUserAdded);
    connect(m_accountsInterface.data(), &AccountInterface::UserDeleted,
            this, &AccountsDataProvider::handleUserDeleted);
    connect(m_accountsInterface.data(), &AccountInterface::rsa_public_keyChanged,
            [this](const QString &publicKey)
            { m_pubkey = publicKey; });

}

AccountsDataProvider::~AccountsDataProvider()
{
    stopBackgroundLoad();
}

void AccountsDataProvider::setShowRoot(bool showRoot)
{
    m_showRoot = showRoot;
    KLOG_DEBUG(qLcGroup) << "show root:" << (m_showRoot ? "true" : "false");
}

void AccountsDataProvider::setShowPasswordExpirationPolicy(bool show)
{
    m_showPasswordExpirationPolicy = show;
}

bool AccountsDataProvider::getShowPasswordExpirationPolicy() const
{
    return m_showPasswordExpirationPolicy;
}

void AccountsDataProvider::loadUsers()
{
    if (m_accountsInterface.isNull())
    {
        return;
    }

    // 加载用户
    QDBusPendingReply<QList<QDBusObjectPath>> getUsersReply = m_accountsInterface->GetNonSystemUsers();
    getUsersReply.waitForFinished();
    if (getUsersReply.isError())
    {
        KLOG_ERROR(qLcGroup) << "get non system users error:"
                     << getUsersReply.error();
        return;
    }
    QList<QDBusObjectPath> objList = getUsersReply.value();

    if (m_showRoot)
    {
        // 将Root用户加入链表中
        auto getRootReply = m_accountsInterface->FindUserById(0);
        getRootReply.waitForFinished();
        if (getRootReply.isError())
        {
            KLOG_ERROR(qLcGroup) << "insert root to users cache failed,"
                         << "cant find root by id:" << getRootReply.error();
        }
        else
        {
            objList.insert(0, getRootReply.value());
        }
    }

    const QString currentUserPath = prepareCurrentUser(objList);

    m_pubkey = m_accountsInterface->rsa_public_key();

    QStringList allPaths;
    for (auto iter = objList.begin(); iter != objList.end(); ++iter)
    {
        allPaths.append(iter->path());
    }
    allPaths.removeOne(currentUserPath);

    if (!allPaths.isEmpty())
    {
        KLOG_DEBUG(qLcGroup) << "load" << allPaths.size() << "users in background";
        startBackgroundLoad(allPaths);
    }
}

QString AccountsDataProvider::prepareCurrentUser(const QList<QDBusObjectPath> &userList)
{
    auto findUserReply = m_accountsInterface->FindUserById(getuid());
    findUserReply.waitForFinished();
    if (findUserReply.isError())
    {
        KLOG_WARNING(qLcGroup) << "find current user failed!";
        return QString();
    }

    const QString currentUserPath = findUserReply.value().path();
    const QVariantMap values = UserLoader::fetchUserValues(currentUserPath);
    m_curUserName = values.value(QStringLiteral("user_name")).toString();
    KLOG_DEBUG(qLcGroup) << "current user:" << m_curUserName;

    // 当前用户不一定在用户列表里（例如未开启 ShowRoot 时的 root），只在会显示时才下发
    if (userList.contains(QDBusObjectPath(currentUserPath)) && !values.isEmpty())
    {
        emitUserAdded(currentUserPath, values);
    }

    return currentUserPath;
}

bool AccountsDataProvider::checkUserNameAvaliable(const QString &userName)
{
    if (m_accountsInterface.isNull())
    {
        return true;
    }

    // 直接问后端这个名字在不在，不再遍历本地所有用户逐个查D-Bus属性：
    // 之前每多一个用户就多一次阻塞往返，用户多的时候点"创建用户"会把界面卡住
    QDBusPendingReply<QDBusObjectPath> findUserReply = m_accountsInterface->FindUserByName(userName);
    findUserReply.waitForFinished();
    if (findUserReply.isError())
    {
        // 后端用错误回复表示没有发现该用户
        KLOG_DEBUG(qLcGroup) << "find user by name failed:" << findUserReply.error();
        return true;
    }

    return false;
}

QString AccountsDataProvider::getCurrentUser()
{
    return m_curUserName;
}

QString AccountsDataProvider::rsaPublicKey()
{
    return m_pubkey;
}

void AccountsDataProvider::handleUserAdded(const QDBusObjectPath &user)
{
    // 新增用户的展示值也放到加载器线程加载，不在主线程等D-Bus返回
    startBackgroundLoad(QStringList() << user.path());
}

void AccountsDataProvider::handleUserDeleted(const QDBusObjectPath &user)
{
    KLOG_DEBUG(qLcGroup) << "delete user:" << user.path();
    emit UserDeleted(user.path());
}

void AccountsDataProvider::handleUserLoaded(const QString &objectPath, const QVariantMap &values)
{
    emitUserAdded(objectPath, values);
}

void AccountsDataProvider::emitUserAdded(const QString &objectPath, const QVariantMap &values)
{
    emit UserAdded(objectPath,
                   values.value(QStringLiteral("user_name")).toString(),
                   values.value(QStringLiteral("icon_file")).toString(),
                   values.value(QStringLiteral("locked")).toBool());
}

void AccountsDataProvider::startBackgroundLoad(const QStringList &objectPaths)
{
    if (objectPaths.isEmpty())
    {
        return;
    }

    if (!m_loaderThread)
    {
        m_loaderThread = new QThread(this);
        m_loader = new UserLoader;
        m_loader->moveToThread(m_loaderThread);

        // 线程结束时由 loader 自身线程删除，避免主线程跨线程 delete
        connect(m_loaderThread, &QThread::finished, m_loader, &QObject::deleteLater);
        connect(m_loader, &UserLoader::userLoaded,
                this, &AccountsDataProvider::handleUserLoaded);

        m_loaderThread->start();
    }

    // 队列连接，实际加载在加载器线程里做，加载完一个回调一个
    QMetaObject::invokeMethod(m_loader, "load", Qt::QueuedConnection, Q_ARG(QStringList, objectPaths));
}

void AccountsDataProvider::stopBackgroundLoad()
{
    if (!m_loaderThread)
    {
        return;
    }

    m_loader->requestStop();
    m_loaderThread->quit();

    if (!m_loaderThread->wait(10000))
    {
        KLOG_WARNING(qLcGroup) << "user loader did not stop in 10s, detach it";
        // 超时：断开业务连接并放弃管理，避免崩溃
        disconnect(m_loader, nullptr, this, nullptr);
        m_loaderThread->setParent(nullptr);
        m_loader = nullptr;
        m_loaderThread = nullptr;
        return;
    }

    // m_loader 已随线程结束被删除，这里只删线程对象
    m_loader = nullptr;
    delete m_loaderThread;
    m_loaderThread = nullptr;
}