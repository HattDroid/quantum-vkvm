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

#include "qvkvm/ServerTaskBarReceiver.h"
#include "qvkvm/win32/MSWindowsTaskBarReceiver.h"
#include "platform/MSWindowsScreen.h"
#include "base/IEventQueue.h"
#include "base/EventTypes.h"

namespace qvkvm {

namespace {

const UINT s_stateToIconID[] =
{
    IDI_TASKBAR_NOT_RUNNING,
    IDI_TASKBAR_NOT_WORKING,
    IDI_TASKBAR_NOT_CONNECTED,
    IDI_TASKBAR_CONNECTED
};

//! The server's tray: adds the client list and the server's menu commands
class MSWindowsServerTaskBarReceiver : public MSWindowsTaskBarReceiver<ServerTaskBarReceiver> {
public:
    MSWindowsServerTaskBarReceiver(HINSTANCE appInstance, const BufferedLogOutputter* logBuffer,
                                   IEventQueue* events) :
        MSWindowsTaskBarReceiver(appInstance, logBuffer, events, s_stateToIconID),
        m_events(events)
    {
        static_assert(sizeof(s_stateToIconID) / sizeof(s_stateToIconID[0]) == kMaxState,
                      "an icon for each state");
        ARCH->addReceiver(this);
    }

    ~MSWindowsServerTaskBarReceiver() override { cleanup(); }

protected:
    // ServerTaskBarReceiver overrides
    void onStatusChanged(Server*) override { refreshStatus(); }

    // MSWindowsTaskBarReceiver overrides
    std::vector<std::string> getStatusList() const override
    {
        // the connected clients: a copy, the list may change once unlocked
        return getClients();
    }

    void runCommand(int id) override
    {
        switch (id) {
        case IDC_RELOAD_CONFIG:
            m_events->add_event(EventType::SERVER_APP_RELOAD_CONFIG, m_events->getSystemTarget());
            break;

        case IDC_FORCE_RECONNECT:
            m_events->add_event(EventType::SERVER_APP_FORCE_RECONNECT, m_events->getSystemTarget());
            break;

        case ID_QVKVM_RESETSERVER:
            m_events->add_event(EventType::SERVER_APP_RESET_SERVER, m_events->getSystemTarget());
            break;
        }
    }

private:
    IEventQueue* m_events;
};

} // namespace

IArchTaskBarReceiver*
createTaskBarReceiver(const BufferedLogOutputter* logBuffer, IEventQueue* events)
{
    MSWindowsServerTaskBarReceiver::setAppIcons();
    return new MSWindowsServerTaskBarReceiver(MSWindowsScreen::getWindowInstance(), logBuffer, events);
}

} // namespace qvkvm
