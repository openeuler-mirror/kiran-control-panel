/**
 * Copyright (c) 2020 ~ 2021 KylinSec Co., Ltd.
 * kiran-cpanel-group is licensed under Mulan PSL v2.
 * You can use this software according to the terms and conditions of the Mulan PSL v2.
 * You may obtain a copy of Mulan PSL v2 at:
 *          http://license.coscl.org.cn/MulanPSL2
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
 * EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
 * MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
 * See the Mulan PSL v2 for more details.
 *
 * Author:     wangshichang <shichang@isrc.iscas.ac.cn>
 */
#include "group-page.h"
#include "accounts-data-provider.h"
#include "add-users-page/add-users-page.h"
#include "create-group-page/create-group-page.h"
#include "group-info-page/group-info-page.h"
#include "group-interface.h"
#include "group-manager.h"
#include "kiran-color-block.h"

#include <kiran-sidebar-item.h>
#include <kiran-sidebar-widget.h>
#include <qt5-log-i.h>
#include <QHBoxLayout>
#include <QIcon>
#include <QListWidgetItem>
#include <QStackedWidget>
#include <QTimer>


#define ITEM_GROUP_OBJ_PATH_ROLE Qt::UserRole + 1

GroupPage::GroupPage(QWidget *parent)
    : QWidget(parent)
{
    // 用户组、用户信息都跟着页面走：切分类时页面被销毁重建，加载线程随之释放
    m_groupManager = new GroupManager(this);
    m_accountsDataProvider = new AccountsDataProvider(this);

    m_workThread.start();
    m_groupInterface = new GroupInterface();
    m_groupInterface->moveToThread(&m_workThread);

    KLOG_INFO() << "WorkThread:" << m_workThread.currentThreadId();
    KLOG_INFO() << "current Thread:" << QThread::currentThreadId();
    initUI();

    // 页面已经把信号接好，再触发加载
    m_groupManager->loadGroups();
    m_accountsDataProvider->loadUsers();
}

GroupPage::~GroupPage()
{
    m_workThread.quit();
    m_workThread.wait();
    delete m_groupInterface;
    m_groupInterface = nullptr;
}

void GroupPage::initUI()
{
    /*初始化界面主布局*/
    auto contentLayout = new QHBoxLayout(this);
    contentLayout->setSpacing(0);
    contentLayout->setObjectName("GroupContentLayout");
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(4);

    /* 侧边栏 */
    auto siderbar = new KiranColorBlock(this);
    contentLayout->addWidget(siderbar);
    siderbar->setObjectName("siderWidget");
    siderbar->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    siderbar->setFixedWidth(272);

    auto vLayout = new QVBoxLayout(siderbar);
    vLayout->setSpacing(0);
    vLayout->setContentsMargins(0, 0, 0, 0);
    vLayout->setObjectName("SiderbarVLayout");

    m_tabList = new KiranSidebarWidget(siderbar);
    m_tabList->viewport()->setAutoFillBackground(false);
    m_tabList->setFrameShape(QFrame::NoFrame);
    m_tabList->setObjectName("tabList");
    m_tabList->setIconSize(QSize(40, 40));
    vLayout->addWidget(m_tabList);
    initGroupList();

    /*内容区域*/
    KiranColorBlock *stackedColorBlock = new KiranColorBlock(this);
    QHBoxLayout *stackedColorBlockLayout = new QHBoxLayout(stackedColorBlock);

    m_stackWidget = new QStackedWidget(this);
    m_stackWidget->setObjectName("StackWidget");
    stackedColorBlockLayout->addWidget(m_stackWidget);
    contentLayout->addWidget(stackedColorBlock);

    m_pageCreateGroup = new CreateGroupPage(m_stackWidget);
    m_stackWidget->insertWidget(PAGE_CREATE_GROUP, m_pageCreateGroup);
    initPageCreateGroup();

    m_pageGroupInfo = new GroupInfoPage(m_groupManager, m_stackWidget);
    m_stackWidget->insertWidget(PAGE_GROUP_INFO, m_pageGroupInfo);
    initPageGroupInfo();

    m_pageAddUsers = new AddUsersPage(m_groupManager, m_stackWidget);
    m_stackWidget->insertWidget(PAGE_ADD_USERS, m_pageAddUsers);
    initPageAddUsers();

    m_stackWidget->setCurrentIndex(PAGE_CREATE_GROUP);

    connectToInfoChange();

    QTimer::singleShot(0, this, &GroupPage::setDefaultSiderbarItem);
}

void GroupPage::initGroupList()
{
    connect(m_tabList, &KiranSidebarWidget::itemSelectionChanged, [this]()
            {
                QList<QListWidgetItem *> selecteds = m_tabList->selectedItems();
                if (selecteds.size() != 1)
                {
                    return;
                }
                QListWidgetItem *item = selecteds.at(0);
                if (item == m_createGroupItem)
                {
                    //重置创建用户组页面
                    m_pageCreateGroup->reset();
                    //切换到创建用户组
                    m_stackWidget->setCurrentIndex(PAGE_CREATE_GROUP);
                }
                else
                {
                    QString groupObjPath = item->data(ITEM_GROUP_OBJ_PATH_ROLE).toString();
                    // 更新用户组信息页面
                    m_pageGroupInfo->setCurrentShowGroupPath(groupObjPath);
                    //切换到用户组信息
                    m_stackWidget->setCurrentIndex(PAGE_GROUP_INFO);
                }
            });

    /// 创建用户组按钮
    m_createGroupItem = new QListWidgetItem(tr("Create new group"), m_tabList);
    m_createGroupItem->setIcon(QIcon::fromTheme("krsvg-create-group-icon"));
    m_tabList->addItem(m_createGroupItem);
}

void GroupPage::deleteSidebarItem(const QString &groupPath)
{
    KLOG_INFO() << "current Thread:" << QThread::currentThreadId();
    auto itemCount = m_tabList->count();
    GroupManager::GroupInfo groupInfo;

    for (int i = 0; i < itemCount; i++)
    {
        auto item = m_tabList->item(i);
        if (item->data(ITEM_GROUP_OBJ_PATH_ROLE) == groupPath)
        {
            delete item;
            break;
        }
    }
    setDefaultSiderbarItem();
}

void GroupPage::updateSidebarItem(const QString &groupPath)
{
    KLOG_INFO() << "current Thread:" << QThread::currentThreadId();
    auto itemCount = m_tabList->count();
    for (int i = 0; i < itemCount; i++)
    {
        auto item = m_tabList->item(i);
        if (item->data(ITEM_GROUP_OBJ_PATH_ROLE) == groupPath)
        {
            GroupManager::GroupInfo groupInfo;
            if (m_groupManager->getGroupInfo(groupPath, groupInfo))
            {
                item->setText(groupInfo.name);
                m_tabList->setCurrentItem(item);

                //  更新用户组信息页面
                m_pageGroupInfo->setCurrentShowGroupPath(groupPath);
                // 切换到用户组信息
                m_stackWidget->setCurrentIndex(PAGE_GROUP_INFO);
            }
        }
    }
}

void GroupPage::initPageCreateGroup()
{
    // 创建用户组页的成员候选列表跟随用户增减
    connect(this, &GroupPage::userAdded, m_pageCreateGroup, &CreateGroupPage::appendUser);
    connect(this, &GroupPage::userDeleted, m_pageCreateGroup, &CreateGroupPage::removeUser);

    // 创建用户组
    connect(m_pageCreateGroup, &CreateGroupPage::requestCreateGroup,
            m_groupInterface, &GroupInterface::doCreateGroup);
    connect(m_groupInterface, &GroupInterface::sigCreateGroupDone,
            m_pageCreateGroup, &CreateGroupPage::handleGroupAdded);
    connect(m_groupInterface, &GroupInterface::sigCreateGroupDone,
            this, &GroupPage::handleGroupCreated);
}

void GroupPage::handleGroupCreated(const QString &groupPath, const QString &errMsg)
{
    if (!errMsg.isEmpty() || groupPath.isEmpty())
    {
        return;
    }

    m_pendingCreatedGroupPath = groupPath;

    for (int i = 0; i < m_tabList->count(); i++)
    {
        QListWidgetItem *item = m_tabList->item(i);
        if (item->data(ITEM_GROUP_OBJ_PATH_ROLE).toString() == groupPath)
        {
            m_tabList->setCurrentItem(item);
            m_pendingCreatedGroupPath.clear();
            break;
        }
    }
}

void GroupPage::initPageGroupInfo()
{
    connect(m_pageGroupInfo, &GroupInfoPage::requestAddUsersPage, [this](QString groupPath)
            {
                m_stackWidget->setCurrentIndex(PAGE_ADD_USERS);
                m_pageAddUsers->updateUsersList(groupPath);
            });

    // 用户组信息页的成员列表跟随用户删除
    connect(this, &GroupPage::userDeleted, m_pageGroupInfo, &GroupInfoPage::removeMember);

    // 从用户组移除用户
    connect(m_pageGroupInfo, &GroupInfoPage::requestRemoveMember,
            m_groupInterface, &GroupInterface::doRemoveMemberFromGroup);
    connect(m_groupInterface, &GroupInterface::sigRemoveMemberFromGroupDone,
            m_pageGroupInfo, &GroupInfoPage::handleMemberRemoved);

    // 添加用户到用户组
    connect(m_groupInterface, &GroupInterface::sigAddUserToGroupDone,
            m_pageGroupInfo, &GroupInfoPage::handleMemberAdded);

    // 删除用户组
    connect(m_pageGroupInfo, &GroupInfoPage::requestDeleteGroup,
            m_groupInterface, &GroupInterface::doDeleteGroup);
    connect(m_groupInterface, &GroupInterface::sigDeleteGroupDone,
            m_pageGroupInfo, &GroupInfoPage::handleGroupDeleted);

    // 更改用户组名
    connect(m_pageGroupInfo, &GroupInfoPage::requestChangeGroupName,
            m_groupInterface, &GroupInterface::doChangeGroupName);
    connect(m_groupInterface, &GroupInterface::sigChangeGroupNameDone,
            m_pageGroupInfo, &GroupInfoPage::handleGroupNameChanged);
}

void GroupPage::initPageAddUsers()
{
    connect(m_pageAddUsers, &AddUsersPage::requestGroupInfoPage, [this]()
            { m_stackWidget->setCurrentIndex(PAGE_GROUP_INFO); });

    // 添加成员页的候选列表跟随用户增减
    connect(this, &GroupPage::userAdded, m_pageAddUsers, &AddUsersPage::appendUser);
    connect(this, &GroupPage::userDeleted, m_pageAddUsers, &AddUsersPage::removeUser);

    // 添加用户到用户组
    connect(m_pageAddUsers, &AddUsersPage::requestAddUserToGroup,
            m_groupInterface, &GroupInterface::doAddUserToGroup);
    connect(m_groupInterface, &GroupInterface::sigAddUserToGroupDone,
            m_pageAddUsers, &AddUsersPage::updateUI);
}

void GroupPage::connectToInfoChange()
{
    connect(m_groupManager, &GroupManager::GroupAdded, this, &GroupPage::addGroup);
    connect(m_groupManager, &GroupManager::GroupDeleted, this, &GroupPage::deleteGroup);
    connect(m_groupManager, &GroupManager::GroupChanged, this, &GroupPage::handleGroupChanged);
    connect(m_accountsDataProvider, &AccountsDataProvider::UserAdded,
            this, &GroupPage::handleUserAdded);
    connect(m_accountsDataProvider, &AccountsDataProvider::UserDeleted,
            this, &GroupPage::handleUserDeleted);
}

void GroupPage::handleUserAdded(const QString &objectPath, const QString &userName,
                                const QString &iconFile, bool locked)
{
    // 下发 UserAdded 的展示值里有头像和锁定状态，group 的页面只需要用户名
    Q_UNUSED(iconFile);
    Q_UNUSED(locked);

    if (userName.isEmpty())
    {
        // 属性读取失败，或者读取途中用户已经被删，没有名字就不往页面上加
        KLOG_WARNING() << "user added without name, ignore, object path:" << objectPath;
        return;
    }

    m_userNameByPath.insert(objectPath, userName);

    // 页面不直接接服务，由这里统一转发
    emit userAdded(userName);
}

void GroupPage::handleUserDeleted(const QString &objectPath)
{
    const QString userName = m_userNameByPath.take(objectPath);
    if (userName.isEmpty())
    {
        // 没记录过名字，说明页面还没收到过这个用户的 UserAdded，界面上也就没有它的条目。
        // 加载线程投递的 UserAdded 若比删除信号还晚到（窗口极小），才会残留一条，重开页面即恢复
        KLOG_WARNING() << "user deleted without known name, object path:" << objectPath;
        return;
    }

    KLOG_DEBUG() << "user deleted, forward" << userName << "to group pages, object path:" << objectPath;

    emit userDeleted(userName);
}

void GroupPage::setDefaultSiderbarItem()
{
    m_tabList->setCurrentRow(0);
}

QSize GroupPage::sizeHint() const
{
    return {780, 657};
}

void GroupPage::jumpToPage(StackWidgetPageEnum page)
{
    if (page == GroupPage::PAGE_CREATE_GROUP)
    {
        m_tabList->setCurrentRow(0);
    }
    else if (page == GroupPage::PAGE_GROUP_INFO)
    {
        // 默认跳转至第一个用户组界面，若无用户组，则跳转至创建界面
        m_tabList->count() >= 2 ? m_tabList->setCurrentRow(1) : m_tabList->setCurrentRow(0);
    }
}

void GroupPage::addGroup(const QString &groupPath, const QString &groupName, qlonglong gid)
{
    KLOG_DEBUG() << "on group added, add group" << groupPath << "to sidebar";

    if (gid < 1000 || gid >= 65534)
    {
        return;
    }

    auto item = new KiranSidebarItem(groupName, m_tabList);
    item->setData(ITEM_GROUP_OBJ_PATH_ROLE, groupPath);
    item->setIcon(QIcon::fromTheme("krsvg-group-icon"));
    m_tabList->addItem(item);

    if (groupPath == m_pendingCreatedGroupPath)
    {
        m_tabList->setCurrentItem(item);
        m_pendingCreatedGroupPath.clear();
    }
}

void GroupPage::deleteGroup(const QString &groupPath)
{
    KLOG_DEBUG() << "on group deleted, delete group" << groupPath << "from sidebar";
    deleteSidebarItem(groupPath);
}

void GroupPage::handleGroupChanged(const QString &groupPath)
{
    KLOG_DEBUG() << "on group changed, update group" << groupPath << "from sidebar";
    updateSidebarItem(groupPath);
}
