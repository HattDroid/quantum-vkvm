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

#include "qvkvm/ServerApp.h"
#include "qvkvm/app_main.h"

#if WINAPI_MSWINDOWS
#include "qvkvm/ServerTaskBarReceiver.h"
#endif

#include <cstdlib>

int main(int argc, char** argv)
{
#ifdef __APPLE__
    /* Silence "is calling TIS/TSM in non-main thread environment" as it is a red
    herring that causes a lot of issues to be filed for the MacOS client/server.
    */
    setenv("OS_ACTIVITY_DT_MODE", "NO", true);
#endif

#if WINAPI_MSWINDOWS
    return qvkvm::app_main<qvkvm::ServerApp>(argc, argv, &qvkvm::createTaskBarReceiver);
#else
    return qvkvm::app_main<qvkvm::ServerApp>(argc, argv, nullptr);
#endif
}
