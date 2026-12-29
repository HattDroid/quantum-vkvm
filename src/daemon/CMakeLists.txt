# Quantum vKVM -- mouse and keyboard sharing utility
# Copyright (C) 2012-2016 Symless Ltd.
# Copyright (C) 2012 Nick Bolton
#
# This package is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# found in the file LICENSE that should have accompanied this file.
#
# This package is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.


# only built for Windows (the service)
set(sources qvkvmd.cpp qvkvmd.rc)
set_property(SOURCE qvkvmd.rc PROPERTY COMPILE_FLAGS /nologo)
set_property(SOURCE qvkvmd.rc PROPERTY COMPILE_DEFINITIONS ${QVKVM_VERSION_DEFINITIONS})

add_executable (qvkvmd WIN32 ${sources})

target_link_libraries (qvkvmd
    arch base common io ipc mt net platform synlib ${libs} ${OPENSSL_LIBS})

install (TARGETS qvkvmd DESTINATION .)
