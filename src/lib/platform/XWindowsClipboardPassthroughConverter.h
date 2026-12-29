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

#pragma once

#include "platform/XWindowsClipboard.h"

namespace qvkvm {

//! Passes data through unchanged
/*!
Used for the formats that travel as is (images and UTF-8 text). Data
read from another program is only accepted if \c is_valid returns true,
so a mislabeled or truncated selection is dropped.
*/
class XWindowsClipboardPassthroughConverter : public IXWindowsClipboardConverter {
public:
    using Validator = bool (*)(const std::string&);

    /*!
    \c name is converted to an atom and that is reported by getAtom().
    */
    XWindowsClipboardPassthroughConverter(Display* display, const char* name,
                                          IClipboard::EFormat format, Validator is_valid);

    // IXWindowsClipboardConverter overrides
    IClipboard::EFormat getFormat() const override { return m_format; }
    Atom getAtom() const override { return m_atom; }
    int getDataSize() const override { return 8; }
    std::string fromIClipboard(const std::string& data) const override { return data; }
    std::string toIClipboard(const std::string& data) const override;

    // validators: check the signature of each format
    static bool is_png(const std::string& data);
    static bool is_jpeg(const std::string& data);
    static bool is_tiff(const std::string& data);
    static bool is_webp(const std::string& data);
    static bool is_not_empty(const std::string& data);

private:
    Atom m_atom;
    IClipboard::EFormat m_format;
    Validator m_is_valid;
};

} // namespace qvkvm
