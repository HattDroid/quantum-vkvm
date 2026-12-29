/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2012-2016 Symless Ltd.
 * Copyright (C) 2002 Chris Schoeneman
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

#include "arch/win32/ArchNetworkWinsock.h"
#include "arch/win32/ArchMultithreadWindows.h"
#include "arch/win32/XArchWindows.h"
#include "arch/IArchMultithread.h"
#include "arch/Arch.h"
#include "arch/XArch.h"

#include <cstdlib>
#include <vector>

namespace qvkvm {

static const int s_family[] = {
    PF_UNSPEC,
    PF_INET,
    PF_INET6,
};
static const int s_type[] = {
    SOCK_DGRAM,
    SOCK_STREAM
};

// true while WSAStartup has succeeded and WSACleanup is still owed
static bool s_started = false;

ArchNetAddressImpl*
ArchNetAddressImpl::alloc(size_t size)
{
    size_t totalSize = size + ADDR_HDR_SIZE;
    ArchNetAddressImpl* addr = (ArchNetAddressImpl*)malloc(totalSize);
    addr->m_len = (int)size;
    return addr;
}


//
// ArchNetworkWinsock
//

ArchNetworkWinsock::ArchNetworkWinsock() = default;

ArchNetworkWinsock::~ArchNetworkWinsock()
{
    // the threads' unblock events: closed before winsock is cleaned up
    // (they were deleted as void*, undefined, and never closed)
    for (WSAEVENT* event : m_unblockEvents) {
        if (s_started) {
            WSACloseEvent(*event);
        }
        delete event;
    }
    m_unblockEvents.clear();

    if (s_started) {
        WSACleanup();
        s_started = false;
    }
}

void
ArchNetworkWinsock::init()
{
    assert(!s_started);

    // ws2_32 is linked directly (it ships with every supported Windows)
    WORD version = MAKEWORD(2 /*major*/, 2 /*minor*/);
    WSADATA data = {};
    // the error first: the data isn't filled in when it fails
    if (WSAStartup(version, &data) != 0) {
        throw XArchNetworkSupport("Cannot load winsock library");
    }
    if (data.wVersion != version) {
        // started, so it must be cleaned up
        WSACleanup();
        throw XArchNetworkSupport("Cannot load winsock library");
    }
    s_started = true;
}

ArchSocket
ArchNetworkWinsock::newSocket(EAddressFamily family, ESocketType type)
{
    // create socket
    SOCKET fd = ::socket(s_family[family], s_type[type], 0);
    if (fd == INVALID_SOCKET) {
        throwError(WSAGetLastError());
    }
    // sockets are inheritable by default, and the service starts the server
    // or client inheriting its handles (for the output pipe): they held the
    // service's IPC sockets, so a restarted service couldn't listen again
    SetHandleInformation(reinterpret_cast<HANDLE>(fd), HANDLE_FLAG_INHERIT, 0);
    try {
        setBlockingOnSocket(fd, false);
        if (family == kINET6) {
            int flag = 0;
            if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&flag), sizeof(flag)) == SOCKET_ERROR)
                throwError(WSAGetLastError());
        }
    }
    catch (...) {
        closesocket(fd);
        throw;
    }

    // allocate socket object
    ArchSocketImpl* socket = new ArchSocketImpl;
    socket->m_socket        = fd;
    socket->m_refCount      = 1;
    socket->m_event         = WSACreateEvent();
    socket->m_pollWrite     = true;
    return socket;
}

ArchSocket
ArchNetworkWinsock::copySocket(ArchSocket s)
{
    assert(s != nullptr);

    // ref the socket and return it
    std::lock_guard<std::mutex> lock(mutex_);
    ++s->m_refCount;
    return s;
}

void
ArchNetworkWinsock::closeSocket(ArchSocket s)
{
    assert(s != nullptr);

    // unref the socket and note if it should be released
    bool doClose = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        doClose = (--s->m_refCount == 0);
    }

    // close the socket if necessary
    if (doClose) {
        if (closesocket(s->m_socket) == SOCKET_ERROR) {
            // close failed.  restore the last ref and throw.
            int err = WSAGetLastError();

            std::lock_guard<std::mutex> lock(mutex_);
            ++s->m_refCount;
            throwError(err);
        }
        WSACloseEvent(s->m_event);
        delete s;
    }
}

void
ArchNetworkWinsock::closeSocketForRead(ArchSocket s)
{
    assert(s != nullptr);

    if (shutdown(s->m_socket, SD_RECEIVE) == SOCKET_ERROR) {
        if (WSAGetLastError() != WSAENOTCONN) {
            throwError(WSAGetLastError());
        }
    }
}

void
ArchNetworkWinsock::closeSocketForWrite(ArchSocket s)
{
    assert(s != nullptr);

    if (shutdown(s->m_socket, SD_SEND) == SOCKET_ERROR) {
        if (WSAGetLastError() != WSAENOTCONN) {
            throwError(WSAGetLastError());
        }
    }
}

void
ArchNetworkWinsock::bindSocket(ArchSocket s, ArchNetAddress addr)
{
    assert(s != nullptr);
    assert(addr != nullptr);

    if (bind(s->m_socket, TYPED_ADDR(struct sockaddr, addr), addr->m_len) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }
}

void
ArchNetworkWinsock::listenOnSocket(ArchSocket s)
{
    assert(s != nullptr);

    // hardcoding backlog
    if (listen(s->m_socket, 3) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }
}

ArchSocket
ArchNetworkWinsock::acceptSocket(ArchSocket s, ArchNetAddress* const addr)
{
    assert(s != nullptr);

    // create new socket and temporary address
    ArchSocketImpl* socket = new ArchSocketImpl;
    ArchNetAddress tmp = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in6));

    // accept on socket
    SOCKET fd = accept(s->m_socket, TYPED_ADDR(struct sockaddr, tmp), &tmp->m_len);
    if (fd == INVALID_SOCKET) {
        int err = WSAGetLastError();
        delete socket;
        free(tmp);
        if (addr) {
            *addr = nullptr;
        }
        if (err == WSAEWOULDBLOCK) {
            return nullptr;
        }
        throwError(err);
    }
    SetHandleInformation(reinterpret_cast<HANDLE>(fd), HANDLE_FLAG_INHERIT, 0);

    try {
        setBlockingOnSocket(fd, false);
    }
    catch (...) {
        closesocket(fd);
        delete socket;
        free(tmp);
        if (addr) {
            *addr = nullptr;
        }
        throw;
    }

    // initialize socket
    socket->m_socket    = fd;
    socket->m_refCount  = 1;
    socket->m_event     = WSACreateEvent();
    socket->m_pollWrite = true;

    // copy address if requested
    if (addr != nullptr) {
        *addr = ARCH->copyAddr(tmp);
    }

    free(tmp);
    return socket;
}

bool
ArchNetworkWinsock::connectSocket(ArchSocket s, ArchNetAddress addr)
{
    assert(s != nullptr);
    assert(addr != nullptr);

    if (connect(s->m_socket, TYPED_ADDR(struct sockaddr, addr),
                            addr->m_len) == SOCKET_ERROR) {
        if (WSAGetLastError() == WSAEISCONN) {
            return true;
        }
        if (WSAGetLastError() == WSAEWOULDBLOCK) {
            return false;
        }
        throwError(WSAGetLastError());
    }
    return true;
}

int
ArchNetworkWinsock::pollSocket(PollEntry pe[], int num, double timeout)
{
    int i;
    DWORD n;

    // prepare sockets and wait list
    bool canWrite = false;
    // a wait takes at most WSA_MAXIMUM_WAIT_EVENTS (64) events, the unblock
    // event included.  with more sockets the wait failed every time, and the
    // multiplexer spun without servicing any: 63 connections to the server's
    // port stopped it.  the sockets past that are only waited on with a
    // short timeout; all of them are checked after the wait.
    const DWORD max_socket_events = WSA_MAXIMUM_WAIT_EVENTS - 1;
    bool too_many = false;
    std::vector<WSAEVENT> events(static_cast<std::size_t>(num) + 1);
    for (i = 0, n = 0; i < num; ++i) {
        // reset return flags
        pe[i].m_revents = 0;

        // set invalid flag if socket is bogus then go to next socket
        if (pe[i].m_socket == nullptr) {
            pe[i].m_revents |= kPOLLNVAL;
            continue;
        }

        // select desired events
        long socketEvents = 0;
        if ((pe[i].m_events & kPOLLIN) != 0) {
            socketEvents |= FD_READ | FD_ACCEPT | FD_CLOSE;
        }
        if ((pe[i].m_events & kPOLLOUT) != 0) {
            socketEvents |= FD_WRITE | FD_CONNECT | FD_CLOSE;

            // if m_pollWrite is false then we assume the socket is
            // writable.  winsock doesn't signal writability except
            // when the state changes from unwritable.
            if (!pe[i].m_socket->m_pollWrite) {
                canWrite         = true;
                pe[i].m_revents |= kPOLLOUT;
            }
        }

        // if no events then ignore socket
        if (socketEvents == 0) {
            continue;
        }

        // select socket for desired events
        WSAEventSelect(pe[i].m_socket->m_socket,
                            pe[i].m_socket->m_event, socketEvents);

        // add socket event to wait list
        if (n < max_socket_events) {
            events[n++] = pe[i].m_socket->m_event;
        } else {
            too_many = true;
        }
    }

    // if no sockets then return immediately
    if (n == 0) {
        return 0;
    }

    // add the unblock event
    ArchMultithreadWindows* mt = ArchMultithreadWindows::getInstance();
    ArchThread thread     = mt->newCurrentThread();
    WSAEVENT* unblockEvent = (WSAEVENT*)mt->getNetworkDataForThread(thread);
    ARCH->closeThread(thread);
    if (unblockEvent == nullptr) {
        unblockEvent  = new WSAEVENT;
        {
            // several threads can poll for the first time at once
            std::lock_guard<std::mutex> lock(mutex_);
            m_unblockEvents.push_back(unblockEvent);
        }
        *unblockEvent = WSACreateEvent();
        mt->setNetworkDataForCurrentThread(unblockEvent);
    }
    events[n++] = *unblockEvent;

    // prepare timeout
    DWORD t = (timeout < 0.0) ? INFINITE : (DWORD)(1000.0 * timeout);
    if (canWrite) {
        // if we know we can write then don't block
        t = 0;
    } else if (too_many && t > 50) {
        t = 50;
    }

    // wait
    DWORD result = WSAWaitForMultipleEvents(n, events.data(), FALSE, t, FALSE);

    // reset the unblock event
    WSAResetEvent(*unblockEvent);

    // handle results
    if (result == WSA_WAIT_FAILED) {
        if (WSAGetLastError() == WSAEINTR) {
            // interrupted system call
            ARCH->testCancelThread();
            return 0;
        }
        throwError(WSAGetLastError());
    }
    if (result == WSA_WAIT_TIMEOUT && !canWrite && !too_many) {
        return 0;
    }
    if (result == WSA_WAIT_EVENT_0 + n - 1) {
        // the unblock event was signalled
        return 0;
    }
    for (i = 0, n = 0; i < num; ++i) {
        // skip events we didn't check
        if (pe[i].m_socket == nullptr ||
            (pe[i].m_events & (kPOLLIN | kPOLLOUT)) == 0) {
            continue;
        }

        // get events
        WSANETWORKEVENTS info;
        if (WSAEnumNetworkEvents(pe[i].m_socket->m_socket,
                            pe[i].m_socket->m_event, &info) == SOCKET_ERROR) {
            continue;
        }
        if ((info.lNetworkEvents & FD_READ) != 0) {
            pe[i].m_revents |= kPOLLIN;
        }
        if ((info.lNetworkEvents & FD_ACCEPT) != 0) {
            pe[i].m_revents |= kPOLLIN;
        }
        if ((info.lNetworkEvents & FD_WRITE) != 0) {
            pe[i].m_revents |= kPOLLOUT;

            // socket is now writable so don't bothing polling for
            // writable until it becomes unwritable.
            pe[i].m_socket->m_pollWrite = false;
        }
        if ((info.lNetworkEvents & FD_CONNECT) != 0) {
            if (info.iErrorCode[FD_CONNECT_BIT] != 0) {
                pe[i].m_revents |= kPOLLERR;
            }
            else {
                pe[i].m_revents |= kPOLLOUT;
                pe[i].m_socket->m_pollWrite = false;
            }
        }
        if ((info.lNetworkEvents & FD_CLOSE) != 0) {
            if (info.iErrorCode[FD_CLOSE_BIT] != 0) {
                pe[i].m_revents |= kPOLLERR;
            }
            else {
                if ((pe[i].m_events & kPOLLIN) != 0) {
                    pe[i].m_revents |= kPOLLIN;
                }
                if ((pe[i].m_events & kPOLLOUT) != 0) {
                    pe[i].m_revents |= kPOLLOUT;
                }
            }
        }
        if (pe[i].m_revents != 0) {
            ++n;
        }
    }

    return (int)n;
}

void
ArchNetworkWinsock::unblockPollSocket(ArchThread thread)
{
    // set the unblock event
    ArchMultithreadWindows* mt = ArchMultithreadWindows::getInstance();
    WSAEVENT* unblockEvent = (WSAEVENT*)mt->getNetworkDataForThread(thread);
    if (unblockEvent != nullptr) {
        WSASetEvent(*unblockEvent);
    }
}

size_t
ArchNetworkWinsock::readSocket(ArchSocket s, void* buf, size_t len)
{
    assert(s != nullptr);

    int n = recv(s->m_socket, static_cast<char*>(buf), (int)len, 0);
    if (n == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEINTR || err == WSAEWOULDBLOCK) {
            return kReadWouldBlock;
        }
        throwError(err);
    }
    return static_cast<size_t>(n);
}

size_t
ArchNetworkWinsock::writeSocket(ArchSocket s, const void* buf, size_t len)
{
    assert(s != nullptr);

    int n = send(s->m_socket, static_cast<const char*>(buf), (int)len, 0);
    if (n == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEINTR) {
            return 0;
        }
        if (err == WSAEWOULDBLOCK) {
            s->m_pollWrite = true;
            return 0;
        }
        throwError(err);
    }
    return static_cast<size_t>(n);
}

void
ArchNetworkWinsock::throwErrorOnSocket(ArchSocket s)
{
    assert(s != nullptr);

    // get the error from the socket layer
    int err  = 0;
    int size = sizeof(err);
    if (getsockopt(s->m_socket, SOL_SOCKET,
                                    SO_ERROR, reinterpret_cast<char*>(&err), &size) == SOCKET_ERROR) {
        err = WSAGetLastError();
    }

    // throw if there's an error
    if (err != 0) {
        throwError(err);
    }
}

void
ArchNetworkWinsock::setBlockingOnSocket(SOCKET s, bool blocking)
{
    assert(s != 0);

    u_long flag = blocking ? 0 : 1;
    if (ioctlsocket(s, FIONBIO, &flag) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }
}

bool
ArchNetworkWinsock::setNoDelayOnSocket(ArchSocket s, bool noDelay)
{
    assert(s != nullptr);

    // get old state
    BOOL oflag;
    int size = sizeof(oflag);
    if (getsockopt(s->m_socket, IPPROTO_TCP,
                                TCP_NODELAY, reinterpret_cast<char*>(&oflag), &size) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }

    // set new state
    BOOL flag = noDelay ? 1 : 0;
    size     = sizeof(flag);
    if (setsockopt(s->m_socket, IPPROTO_TCP,
                                TCP_NODELAY, reinterpret_cast<const char*>(&flag), size) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }

    return (oflag != 0);
}

bool
ArchNetworkWinsock::setReuseAddrOnSocket(ArchSocket s, bool reuse)
{
    assert(s != nullptr);

    // get old state
    BOOL oflag;
    int size = sizeof(oflag);
    if (getsockopt(s->m_socket, SOL_SOCKET,
                                SO_REUSEADDR, reinterpret_cast<char*>(&oflag), &size) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }

    // set new state
    BOOL flag = reuse ? 1 : 0;
    size     = sizeof(flag);
    if (setsockopt(s->m_socket, SOL_SOCKET,
                                SO_REUSEADDR, reinterpret_cast<const char*>(&flag), size) == SOCKET_ERROR) {
        throwError(WSAGetLastError());
    }

    return (oflag != 0);
}

std::string
ArchNetworkWinsock::getHostName()
{
    char name[256];
    if (gethostname(name, sizeof(name)) == -1) {
        name[0] = '\0';
    }
    else {
        name[sizeof(name) - 1] = '\0';
    }
    return name;
}

ArchNetAddress
ArchNetworkWinsock::newAnyAddr(EAddressFamily family)
{
    ArchNetAddressImpl* addr = nullptr;
    switch (family) {
    case kINET: {
        addr = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in));
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
        memset(ipAddr, 0, sizeof(struct sockaddr_in));
        ipAddr->sin_family         = AF_INET;
        ipAddr->sin_addr.s_addr    = INADDR_ANY;
        break;
    }

    case kINET6: {
        addr = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in6));
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
        memset(ipAddr, 0, sizeof(struct sockaddr_in6));
        ipAddr->sin6_family         = AF_INET6;
        memcpy(&ipAddr->sin6_addr, &in6addr_any, sizeof(in6addr_any));
        break;
    }

    default:
        assert(0 && "invalid family");
    }
    return addr;
}

ArchNetAddress
ArchNetworkWinsock::copyAddr(ArchNetAddress addr)
{
    assert(addr != nullptr);

    ArchNetAddressImpl* copy = ArchNetAddressImpl::alloc(addr->m_len);
    memcpy(TYPED_ADDR(void, copy), TYPED_ADDR(void, addr), addr->m_len);
    return copy;
}

ArchNetAddress
ArchNetworkWinsock::nameToAddr(const std::string& name)
{
    // allocate address

    // (allocated with alloc(), like every other address: closeAddr() frees
    // it with free(), which didn't match the new it was allocated with)
    ArchNetAddressImpl* addr = ArchNetAddressImpl::alloc(sizeof(struct sockaddr_in6));

    struct addrinfo hints;
    struct addrinfo *p;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    int ret = -1;

    // (getaddrinfo() is thread safe: holding the lock over a name lookup,
    // which can take seconds, stalled closing and copying sockets)
    if ((ret = getaddrinfo(name.c_str(), nullptr, &hints, &p)) != 0) {
        free(addr);
        throwNameError(ret);
    }

    if (p->ai_family == AF_INET) {
        addr->m_len = (socklen_t)sizeof(struct sockaddr_in);
    } else {
        addr->m_len = (socklen_t)sizeof(struct sockaddr_in6);
    }

    memcpy(&addr->m_addr, p->ai_addr, addr->m_len);
    freeaddrinfo(p);
    return addr;
}

void
ArchNetworkWinsock::closeAddr(ArchNetAddress addr)
{
    assert(addr != nullptr);

    free(addr);
}

std::string
ArchNetworkWinsock::addrToString(ArchNetAddress addr)
{
    assert(addr != nullptr);

    switch (getAddrFamily(addr)) {
    case kINET: {
        char strAddr[INET_ADDRSTRLEN];
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
        if (inet_ntop(AF_INET, &ipAddr->sin_addr, strAddr, INET_ADDRSTRLEN) == nullptr) {
            return {};
        }
        return strAddr;
    }

    case kINET6: {
        char strAddr[INET6_ADDRSTRLEN];
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
        inet_ntop(AF_INET6, &ipAddr->sin6_addr, strAddr, INET6_ADDRSTRLEN);
        return strAddr;
    }

    default:
        assert(0 && "unknown address family");
        return "";
    }
}

IArchNetwork::EAddressFamily
ArchNetworkWinsock::getAddrFamily(ArchNetAddress addr)
{
    assert(addr != nullptr);

    switch (addr->m_addr.ss_family) {
    case AF_INET:
        return kINET;

    case AF_INET6:
        return kINET6;

    default:
        return kUNKNOWN;
    }
}

void
ArchNetworkWinsock::setAddrPort(ArchNetAddress addr, int port)
{
    assert(addr != nullptr);

    switch (getAddrFamily(addr)) {
    case kINET: {
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in, addr);
        ipAddr->sin_port = htons(static_cast<u_short>(port));
        break;
    }

    case kINET6: {
        auto* ipAddr = TYPED_ADDR(struct sockaddr_in6, addr);
        ipAddr->sin6_port = htons(static_cast<u_short>(port));
        break;
    }

    default:
        assert(0 && "unknown address family");
        break;
    }
}

bool
ArchNetworkWinsock::isEqualAddr(ArchNetAddress a, ArchNetAddress b)
{
    return (a == b || (a->m_len == b->m_len &&
            memcmp(&a->m_addr, &b->m_addr, a->m_len) == 0));
}

void
ArchNetworkWinsock::throwError(int err)
{
    switch (err) {
    case WSAEACCES:
        throw XArchNetworkAccess(error_code_to_string_winsock(err));

    case WSAEMFILE:
    case WSAENOBUFS:
    case WSAENETDOWN:
        throw XArchNetworkResource(error_code_to_string_winsock(err));

    case WSAEPROTOTYPE:
    case WSAEPROTONOSUPPORT:
    case WSAEAFNOSUPPORT:
    case WSAEPFNOSUPPORT:
    case WSAESOCKTNOSUPPORT:
    case WSAEINVAL:
    case WSAENOPROTOOPT:
    case WSAEOPNOTSUPP:
    case WSAESHUTDOWN:
    case WSANOTINITIALISED:
    case WSAVERNOTSUPPORTED:
    case WSASYSNOTREADY:
        throw XArchNetworkSupport(error_code_to_string_winsock(err));

    case WSAEADDRNOTAVAIL:
        throw XArchNetworkNoAddress(error_code_to_string_winsock(err));

    case WSAEADDRINUSE:
        throw XArchNetworkAddressInUse(error_code_to_string_winsock(err));

    case WSAEHOSTUNREACH:
    case WSAENETUNREACH:
        throw XArchNetworkNoRoute(error_code_to_string_winsock(err));

    case WSAENOTCONN:
        throw XArchNetworkNotConnected(error_code_to_string_winsock(err));

    case WSAEDISCON:
        throw XArchNetworkShutdown(error_code_to_string_winsock(err));

    case WSAENETRESET:
    case WSAECONNABORTED:
    case WSAECONNRESET:
        throw XArchNetworkDisconnected(error_code_to_string_winsock(err));

    case WSAECONNREFUSED:
        throw XArchNetworkConnectionRefused(error_code_to_string_winsock(err));

    case WSAEHOSTDOWN:
    case WSAETIMEDOUT:
        throw XArchNetworkTimedOut(error_code_to_string_winsock(err));

    case WSAHOST_NOT_FOUND:
        throw XArchNetworkNameUnknown(error_code_to_string_winsock(err));

    case WSANO_DATA:
        throw XArchNetworkNameNoAddress(error_code_to_string_winsock(err));

    case WSANO_RECOVERY:
        throw XArchNetworkNameFailure(error_code_to_string_winsock(err));

    case WSATRY_AGAIN:
        throw XArchNetworkNameUnavailable(error_code_to_string_winsock(err));

    default:
        throw XArchNetwork(error_code_to_string_winsock(err));
    }
}

void
ArchNetworkWinsock::throwNameError(int err)
{
    switch (err) {
    case WSAHOST_NOT_FOUND:
        throw XArchNetworkNameUnknown(error_code_to_string_winsock(err));

    case WSANO_DATA:
        throw XArchNetworkNameNoAddress(error_code_to_string_winsock(err));

    case WSANO_RECOVERY:
        throw XArchNetworkNameFailure(error_code_to_string_winsock(err));

    case WSATRY_AGAIN:
        throw XArchNetworkNameUnavailable(error_code_to_string_winsock(err));

    default:
        throw XArchNetworkName(error_code_to_string_winsock(err));
    }
}

} // namespace qvkvm
