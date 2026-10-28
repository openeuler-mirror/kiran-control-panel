/**
 * Copyright (c) 2020 ~ 2022 KylinSec Co., Ltd.
 * kiran-control-panel is licensed under Mulan PSL v2.
 * You can use this software according to the terms and conditions of the Mulan PSL v2.
 * You may obtain a copy of Mulan PSL v2 at:
 *          http://license.coscl.org.cn/MulanPSL2
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
 * EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
 * MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
 * See the Mulan PSL v2 for more details.
 *
 * Author:     liuxinhao <liuxinhao@kylinsec.com.cn>
 */

#ifndef KIRAN_CONTROL_PANEL_KIRAN_ROUNDED_TRAY_POPUP_H
#define KIRAN_CONTROL_PANEL_KIRAN_ROUNDED_TRAY_POPUP_H

#include <QWidget>

class QLayout;
class KiranRoundedTrayPopup : public QWidget
{
    Q_OBJECT
public:
    /// 窗口类型默认为 Qt::Popup（行为与历史版本一致，如 audio 托盘弹窗）。
    /// 若不希望 grab 输入的子类可在构造时传入对应的窗口类型，避免在构造体里事后 setWindowFlags 覆盖。
    explicit KiranRoundedTrayPopup(QWidget* parent = nullptr,
                                   Qt::WindowFlags flags = Qt::Popup | Qt::BypassWindowManagerHint);
    ~KiranRoundedTrayPopup();

    int getMargin() const;
    void setContentWidget(QWidget* widget);
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateContentMask(QWidget* widget);
    void init();

private:
    const int m_margin = 0;
    QLayout* m_contentLayout;
    QWidget* m_contentWidget = nullptr;
};

#endif  // KIRAN_CONTROL_PANEL_KIRAN_ROUNDED_TRAY_POPUP_H
