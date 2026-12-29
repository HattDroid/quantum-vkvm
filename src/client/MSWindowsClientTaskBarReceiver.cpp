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

#include "qvkvm/ClientTaskBarReceiver.h"
#include "qvkvm/win32/MSWindowsTaskBarReceiver.h"
#include "platform/MSWindowsScreen.h"

namespace qvkvm {

namespace {

const UINT s_stateToIconID[] =
{
    IDI_TASKBAR_NOT_RUNNING,
    IDI_TASKBAR_NOT_WORKING,
    IDI_TASKBAR_NOT_CONNECTED,
    IDI_TASKBAR_NOT_CONNECTED,
    IDI_TASKBAR_CONNECTED
};

//! The client's tray
class MSWindowsClientTaskBarReceiver : public MSWindowsTaskBarReceiver<ClientTaskBarReceiver> {
public:
    MSWindowsClientTaskBarReceiver(HINSTANCE appInstance, const BufferedLogOutputter* logBuffer,
                                   IEventQueue* events) :
        MSWindowsTaskBarReceiver(appInstance, logBuffer, events, s_stateToIconID)
    {
        static_assert(sizeof(s_stateToIconID) / sizeof(s_stateToIconID[0]) == kMaxState,
                      "an icon for each state");
        ARCH->addReceiver(this);
    }

    ~MSWindowsClientTaskBarReceiver() override { cleanup(); }

protected:
    // ClientTaskBarReceiver overrides
    void onStatusChanged(Client*) override { refreshStatus(); }
};

} // namespace

IArchTaskBarReceiver*
createTaskBarReceiver(const BufferedLogOutputter* logBuffer, IEventQueue* events)
{
    MSWindowsClientTaskBarReceiver::setAppIcons();
    return new MSWindowsClientTaskBarReceiver(MSWindowsScreen::getWindowInstance(), logBuffer, events);
}

} // namespace qvkvm
