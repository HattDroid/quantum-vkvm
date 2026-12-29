/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2026 Quantum vKVM contributors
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

#include "qvkvm/ClipboardChunk.h"
#include "qvkvm/clipboard_types.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace qvkvm {

class IStream;

//! Sends clipboards to the other computer a piece at a time
/*!
The next piece is only written once the connection has sent nearly all it
had, so the mouse and keyboard messages go out between the pieces instead
of waiting for the whole clipboard, and only a piece is held in the
connection's buffer instead of a copy of everything.

Used on the main thread.  The owner calls on_drained() when its stream
sends STREAM_OUTPUT_DRAINED.
*/
class ClipboardSender {
public:
    using WriteChunk = std::function<void(const ClipboardChunk&)>;

    //! \c write sends a chunk on \c stream
    ClipboardSender(IStream* stream, WriteChunk write);

    //! Send clipboard \c id
    /*!
    If the last thing queued is clipboard \c id, it is replaced: the
    newer data makes it useless.  When its transfer had already begun,
    it starts over, and the receiver drops what it got.
    */
    void send(ClipboardID id, std::uint32_t sequence, std::string data);

    //! Tell the receiver clipboard \c id is a copy of clipboard \c source
    /*!
    Sent after everything queued before it.
    */
    void mirror(ClipboardID id, std::uint32_t sequence, ClipboardID source);

    //! The stream sent what it had: send more
    void on_drained();

    //! Drop everything not sent yet
    void clear();

private:
    struct Item {
        ClipboardID m_id;
        std::uint32_t m_sequence;
        bool m_mirror;
        ClipboardID m_source;      // for a mirror
        std::string m_data;        // for a transfer
        bool m_started = false;    // the start was sent
        std::size_t m_offset = 0;  // of the next data chunk
    };

    void pump();
    void write_next(Item& item, bool& done);

    IStream* m_stream;
    WriteChunk m_write;
    std::deque<Item> m_queue;
    bool m_waiting = false;    // for STREAM_OUTPUT_DRAINED
};

} // namespace qvkvm
