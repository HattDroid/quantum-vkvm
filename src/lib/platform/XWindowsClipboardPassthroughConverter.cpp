/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2023 Draekko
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

#include "platform/XWindowsClipboardPassthroughConverter.h"

#include <cstring>

namespace qvkvm {

XWindowsClipboardPassthroughConverter::XWindowsClipboardPassthroughConverter(
        Display* display, const char* name, IClipboard::EFormat format, Validator is_valid) :
    m_atom(XInternAtom(display, name, False)),
    m_format(format),
    m_is_valid(is_valid)
{
}

std::string XWindowsClipboardPassthroughConverter::toIClipboard(const std::string& data) const
{
    if (!m_is_valid(data)) {
        return {};
    }
    return data;
}

namespace {

bool starts_with(const std::string& data, const char* signature, std::size_t size)
{
    return data.size() >= size && std::memcmp(data.data(), signature, size) == 0;
}

} // namespace

bool XWindowsClipboardPassthroughConverter::is_png(const std::string& data)
{
    // the whole 8 byte header must be there, the first 4 bytes are checked
    return data.size() >= 8 && starts_with(data, "\x89PNG", 4);
}

bool XWindowsClipboardPassthroughConverter::is_jpeg(const std::string& data)
{
    return starts_with(data, "\xFF\xD8\xFF", 3);
}

bool XWindowsClipboardPassthroughConverter::is_tiff(const std::string& data)
{
    // little endian or big endian
    return starts_with(data, "II\x2A\x00", 4) || starts_with(data, "MM\x00\x2A", 4);
}

bool XWindowsClipboardPassthroughConverter::is_webp(const std::string& data)
{
    return data.size() >= 12 && starts_with(data, "RIFF", 4) &&
           std::memcmp(data.data() + 8, "WEBP", 4) == 0;
}

bool XWindowsClipboardPassthroughConverter::is_not_empty(const std::string& data)
{
    return !data.empty();
}

} // namespace qvkvm
