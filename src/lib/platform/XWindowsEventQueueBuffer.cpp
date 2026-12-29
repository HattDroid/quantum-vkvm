/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2012-2016 Symless Ltd.
 * Copyright (C) 2004 Chris Schoeneman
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
#include <cassert>
#include "platform/XWindowsEventQueueBuffer.h"

#include "mt/Thread.h"
#include "base/Event.h"
#include "base/IEventQueue.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>

namespace qvkvm {

XWindowsEventQueueBuffer::XWindowsEventQueueBuffer(IXWindowsImpl* impl,
        Display* display, Window window, IEventQueue* events) :
    m_display(display),
    m_waiting(false),
    m_events(events)
{
    m_impl = impl;
    assert(m_display != nullptr);
    assert(window != None);
    (void) window;

    // the pipe wakes a thread waiting in poll() when one of our events is
    // added.  (close-on-exec: not for the programs we start; and not just
    // asserted, a release build went on with whatever the descriptors held)
    if (pipe2(m_pipefd, O_NONBLOCK | O_CLOEXEC) != 0) {
        throw std::runtime_error(std::string("cannot create the event pipe: ") +
                                 std::strerror(errno));
    }
}

XWindowsEventQueueBuffer::~XWindowsEventQueueBuffer()
{
    close(m_pipefd[0]);
    close(m_pipefd[1]);
}

int XWindowsEventQueueBuffer::getPendingCountLocked()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!m_userEvents.empty()) {
        return static_cast<int>(m_userEvents.size());
    }
    // work around a bug in old libx11 which causes the first XPending not to read events under
    // certain conditions. The issue happens when libx11 has not yet received replies for all
    // flushed events. In that case, internally XPending will not try to process received events
    // as the reply for the last event was not found. As a result, XPending will return the number
    // of pending events without regard to the events it has just read.
    // https://gitlab.freedesktop.org/xorg/lib/libx11/-/merge_requests/1 fixes this on libx11 side.
    m_impl->XPending(m_display);
    return m_impl->XPending(m_display);
}

void
XWindowsEventQueueBuffer::waitForEvent(double dtimeout)
{
    Thread::testCancel();

    // clear out the pipe in preparation for waiting.  (an event added
    // after this but before m_waiting is set is seen in the queue below)
    char buf[16];
    while (read(m_pipefd[0], buf, sizeof(buf)) > 0) {
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        // we're now waiting for events: from here on addEvent() writes
        // to the pipe
        m_waiting = true;

        // push out pending requests before sleeping
        m_impl->XFlush(m_display);
    }

    // use poll() to wait for a message from the X server, one of our own
    // events or the timeout.  events that Xlib read into its own buffer
    // without the socket being readable any more are caught by checking
    // the pending count before each poll.
    struct pollfd pfds[2];
    pfds[0].fd     = ConnectionNumber(m_display);
    pfds[0].events = POLLIN;
    pfds[1].fd     = m_pipefd[0];
    pfds[1].events = POLLIN;
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::duration<double>(dtimeout < 0.0 ? 0.0 : dtimeout);
    while (getPendingCountLocked() == 0) {
        int timeout = -1;
        if (dtimeout >= 0.0) {
            auto left = std::chrono::duration_cast<std::chrono::microseconds>(
                            deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                break;
            }
            // round up, so that we don't wake up just before the deadline
            timeout = static_cast<int>((left + 999) / 1000);
        }
        int retval = poll(pfds, 2, timeout);
        if (retval < 0 && errno != EINTR) {
            break;
        }
        if (retval > 0 && (pfds[1].revents & POLLIN) != 0) {
            // woken by addEvent(): drain the pipe
            while (read(m_pipefd[0], buf, sizeof(buf)) > 0) {
            }
        }
        if (retval > 0) {
            break;
        }
    }

    {
        // we're no longer waiting for events
        std::lock_guard<std::mutex> lock(mutex_);
        m_waiting = false;
    }

    Thread::testCancel();
}

IEventQueueBuffer::Type XWindowsEventQueueBuffer::getEvent(Event& event, std::uint32_t& dataID)
{
    std::lock_guard<std::mutex> lock(mutex_);

    // one of ours, unless the last one was ours too and an X event has
    // already been read (isEmpty() reads them in)
    if (!m_userEvents.empty() &&
        (!m_lastWasUser || m_impl->XEventsQueued(m_display, QueuedAlready) == 0)) {
        dataID = m_userEvents.front();
        m_userEvents.pop_front();
        m_lastWasUser = true;
        return kUser;
    }
    m_lastWasUser = false;

    // isEmpty() found something waiting and it's not ours: an X event
    m_impl->XNextEvent(m_display, &m_event);
    event = Event(EventType::SYSTEM, m_events->getSystemTarget(),
                  create_event_data<XEvent*>(&m_event));
    return kSystem;
}

bool XWindowsEventQueueBuffer::addEvent(std::uint32_t dataID)
{
    // no use of the display here, so any thread may add events at any time
    std::lock_guard<std::mutex> lock(mutex_);
    m_userEvents.push_back(dataID);

    // wake a thread waiting in poll().  (a full pipe is readable already)
    if (m_waiting) {
        ssize_t write_response = write(m_pipefd[1], "!", 1);
        (void) write_response;
    }
    return true;
}

bool
XWindowsEventQueueBuffer::isEmpty() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    // XPending also flushes our requests and reads waiting X events in,
    // even when our own events are queued, so neither kind starves
    const int pending = m_impl->XPending(m_display);
    return pending == 0 && m_userEvents.empty();
}

} // namespace qvkvm
