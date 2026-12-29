/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2012-2016 Symless Ltd.
 * Copyright (C) 2003 Chris Schoeneman
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 *
 * This package is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include "qvkvm/win32/tray_resource.h"
#include "platform/MSWindowsClipboard.h"
#include "arch/win32/ArchTaskBarWindows.h"
#include "arch/win32/ArchMiscWindows.h"
#include "arch/Arch.h"
#include "base/Log.h"
#include "base/log_outputters.h"
#include "common/win32/encoding_utilities.h"
#include "common/win32/winapi.h"

#include <string>
#include <vector>

namespace qvkvm {

//! The tray icon, menu and status window, shared by the server and the client
/*!
\c Base is ServerTaskBarReceiver or ClientTaskBarReceiver.  The most derived
class adds itself with ARCH->addReceiver() at the end of its constructor and
calls cleanup() in its destructor, so the task bar thread never sees it half
built or half destroyed.
*/
template <class Base>
class MSWindowsTaskBarReceiver : public Base {
public:
    //! \c stateToIconID has an icon ID for each state of \c Base
    MSWindowsTaskBarReceiver(HINSTANCE appInstance, const BufferedLogOutputter* logBuffer,
                             IEventQueue* events, const UINT* stateToIconID) :
        Base(events),
        m_appInstance(appInstance),
        m_logBuffer(logBuffer)
    {
        for (int i = 0; i < Base::kMaxState; ++i) {
            m_icon[i] = loadIcon(stateToIconID[i]);
        }
        m_menu = LoadMenu(m_appInstance, MAKEINTRESOURCE(IDR_TASKBAR));

        // don't create the window yet.  we'll create it on demand.  this
        // has the side benefit of being created in the thread used for
        // the task bar.  that's good because it means the existence of
        // the window won't prevent changing the main thread's desktop.
    }

    // IArchTaskBarReceiver overrides
    void cleanup() override
    {
        ARCH->removeReceiver(this);
        for (HICON& icon : m_icon) {
            if (icon != nullptr) {
                DestroyIcon(icon);
                icon = nullptr;
            }
        }
        if (m_menu != nullptr) {
            DestroyMenu(m_menu);
            m_menu = nullptr;
        }
        destroyWindow();
    }

    void showStatus() override
    {
        // create the window
        createWindow();

        // get the current status (and the server's clients) under the lock
        this->lock();
        const std::string status = this->getToolTip();
        const std::vector<std::string> list = getStatusList();
        this->unlock();

        // update dialog
        HWND child = GetDlgItem(m_window, IDC_TASKBAR_STATUS_STATUS);
        // (UTF-8: through the ANSI call, names not in ASCII were garbled)
        SendMessageW(child, WM_SETTEXT, 0, (LPARAM)utf8_to_win_char(status).data());
        // only the server's dialog has the list
        child = GetDlgItem(m_window, IDC_TASKBAR_STATUS_CLIENTS);
        if (child != nullptr) {
            SendMessage(child, LB_RESETCONTENT, 0, 0);
            for (auto index = list.begin(); index != list.end(); ) {
                const auto item = utf8_to_win_char(*index);
                if (++index == list.end()) {
                    SendMessageW(child, LB_ADDSTRING, 0, (LPARAM)item.data());
                }
                else {
                    SendMessageW(child, LB_INSERTSTRING, (WPARAM)-1, (LPARAM)item.data());
                }
            }
        }

        if (!IsWindowVisible(m_window)) {
            positionByCursor();
        }
    }

    void runMenu(int x, int y) override
    {
        // do popup menu.  we need a window to pass to TrackPopupMenu().
        // the SetForegroundWindow() and SendMessage() calls around
        // TrackPopupMenu() are to get the menu to be dismissed when
        // another window gets activated and are just one of those
        // win32 weirdnesses.
        createWindow();
        SetForegroundWindow(m_window);
        HMENU menu = GetSubMenu(m_menu, 0);
        SetMenuDefaultItem(menu, IDC_TASKBAR_STATUS, FALSE);
        HMENU logLevelMenu = GetSubMenu(menu, 2);
        CheckMenuRadioItem(logLevelMenu, 0, 6, CLOG->getFilter() - kERROR, MF_BYPOSITION);
        int n = TrackPopupMenu(menu, TPM_NONOTIFY | TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_RIGHTBUTTON,
                               x, y, 0, m_window, nullptr);
        SendMessage(m_window, WM_NULL, 0, 0);

        // perform the requested operation
        switch (n) {
        case IDC_TASKBAR_STATUS:            showStatus(); break;
        case IDC_TASKBAR_LOG:               copyLog(); break;
        case IDC_TASKBAR_LOG_LEVEL_ERROR:   CLOG->setFilter(kERROR); break;
        case IDC_TASKBAR_LOG_LEVEL_WARNING: CLOG->setFilter(kWARNING); break;
        case IDC_TASKBAR_LOG_LEVEL_NOTE:    CLOG->setFilter(kNOTE); break;
        case IDC_TASKBAR_LOG_LEVEL_INFO:    CLOG->setFilter(kINFO); break;
        case IDC_TASKBAR_LOG_LEVEL_DEBUG:   CLOG->setFilter(kDEBUG); break;
        case IDC_TASKBAR_LOG_LEVEL_DEBUG1:  CLOG->setFilter(kDEBUG1); break;
        case IDC_TASKBAR_LOG_LEVEL_DEBUG2:  CLOG->setFilter(kDEBUG2); break;
        case IDC_TASKBAR_QUIT:              this->quit(); break;
        default:                            runCommand(n); break;
        }
    }

    void primaryAction() override { showStatus(); }

    IArchTaskBarReceiver::Icon getIcon() const override
    {
        return static_cast<IArchTaskBarReceiver::Icon>(m_icon[this->getStatus()]);
    }

    //! Sets the program's icons; call before creating the receiver
    static void setAppIcons()
    {
        HINSTANCE instance = ArchMiscWindows::instanceWin32();
        ArchMiscWindows::setIcons(
            (HICON)LoadImage(instance, MAKEINTRESOURCE(IDI_QVKVM), IMAGE_ICON, 32, 32, LR_SHARED),
            (HICON)LoadImage(instance, MAKEINTRESOURCE(IDI_QVKVM), IMAGE_ICON, 16, 16, LR_SHARED));
    }

protected:
    //! Lines for the status window's list, called under the lock
    virtual std::vector<std::string> getStatusList() const { return {}; }

    //! Runs a menu command that isn't shared
    virtual void runCommand(int /*id*/) { }

    //! Shows the new status if the status window is open
    void refreshStatus()
    {
        if (IsWindowVisible(m_window)) {
            showStatus();
        }
    }

    void copyLog() const
    {
        if (m_logBuffer == nullptr) {
            return;
        }
        // collect log buffer
        std::string data = m_logBuffer->getText();
        if (data.empty()) {
            return;
        }
        // copy log to clipboard
        MSWindowsClipboard clipboard(m_window);
        // (another program may hold the clipboard)
        if (!clipboard.open(0)) {
            return;
        }
        clipboard.emptyUnowned();
        clipboard.add(IClipboard::kText, data);
        clipboard.close();
    }

private:
    HICON loadIcon(UINT id)
    {
        return static_cast<HICON>(LoadImage(m_appInstance, MAKEINTRESOURCE(id), IMAGE_ICON,
                                            0, 0, LR_DEFAULTCOLOR));
    }

    void positionByCursor()
    {
        POINT cursorPos;
        GetCursorPos(&cursorPos);
        RECT windowRect;
        GetWindowRect(m_window, &windowRect);
        int  x = cursorPos.x;
        int  y = cursorPos.y;
        int fw = GetSystemMetrics(SM_CXDLGFRAME);
        int fh = GetSystemMetrics(SM_CYDLGFRAME);
        int ww = windowRect.right  - windowRect.left;
        int wh = windowRect.bottom - windowRect.top;
        int sw = GetSystemMetrics(SM_CXFULLSCREEN);
        int sh = GetSystemMetrics(SM_CYFULLSCREEN);
        if (fw < 1) {
            fw = 1;
        }
        if (fh < 1) {
            fh = 1;
        }
        if (x + ww - fw > sw) {
            x -= ww - fw;
        }
        else {
            x -= fw;
        }
        if (x < 0) {
            x = 0;
        }
        if (y + wh - fh > sh) {
            y -= wh - fh;
        }
        else {
            y -= fh;
        }
        if (y < 0) {
            y = 0;
        }
        SetWindowPos(m_window, HWND_TOPMOST, x, y, ww, wh, SWP_SHOWWINDOW);
    }

    void createWindow()
    {
        // ignore if already created
        if (m_window != nullptr) {
            return;
        }

        // get the status dialog
        m_window = CreateDialogParam(m_appInstance, MAKEINTRESOURCE(IDD_TASKBAR_STATUS), nullptr,
                                     (DLGPROC)&MSWindowsTaskBarReceiver::staticDlgProc,
                                     reinterpret_cast<LPARAM>(static_cast<void*>(this)));

        // window should appear on top of everything, including (especially)
        // the task bar.
        LONG_PTR style = GetWindowLongPtr(m_window, GWL_EXSTYLE);
        style |= WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        SetWindowLongPtr(m_window, GWL_EXSTYLE, style);

        // tell the task bar about this dialog
        ArchTaskBarWindows::addDialog(m_window);
    }

    void destroyWindow()
    {
        if (m_window != nullptr) {
            ArchTaskBarWindows::removeDialog(m_window);
            DestroyWindow(m_window);
            m_window = nullptr;
        }
    }

    static BOOL CALLBACK staticDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        // the receiver is only needed to know the window was set up
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtr(hwnd, GWLP_USERDATA, lParam);
            // use default focus
            return TRUE;
        }
        if (GetWindowLongPtr(hwnd, GWLP_USERDATA) == 0) {
            return FALSE;
        }
        // hide when another window is activated
        if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return FALSE;
    }

    HINSTANCE m_appInstance;
    HWND m_window = nullptr;
    HMENU m_menu = nullptr;
    HICON m_icon[Base::kMaxState] = {};
    const BufferedLogOutputter* m_logBuffer;
};

} // namespace qvkvm
