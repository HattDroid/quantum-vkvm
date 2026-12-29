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

#include "qvkvm/ClipboardSender.h"
#include "io/IStream.h"
#include "base/Log.h"

#include <algorithm>
#include <utility>

namespace qvkvm {

namespace {

// the size of a data chunk
const std::size_t kChunkSize = 32 * 1024;

// more is written while less than this is waiting in the stream.  the
// system's socket buffer behind it keeps the connection busy meanwhile.
const std::uint32_t kLowWater = 32 * 1024;

} // namespace

ClipboardSender::ClipboardSender(IStream* stream, WriteChunk write) :
    m_stream(stream),
    m_write(std::move(write))
{
}

void ClipboardSender::send(ClipboardID id, std::uint32_t sequence, std::string data)
{
    if (!m_queue.empty() && !m_queue.back().m_mirror && m_queue.back().m_id == id) {
        // nothing after it uses it: replace it.  (a new start makes the
        // receiver drop a transfer it was in the middle of.)
        Item& item = m_queue.back();
        if (item.m_started) {
            LOG_DEBUG("clipboard %d changed while it was sent, starting over", id);
        }
        item.m_sequence = sequence;
        item.m_data = std::move(data);
        item.m_started = false;
        item.m_offset = 0;
    } else {
        m_queue.push_back(Item{id, sequence, false, 0, std::move(data)});
    }
    pump();
}

void ClipboardSender::mirror(ClipboardID id, std::uint32_t sequence, ClipboardID source)
{
    m_queue.push_back(Item{id, sequence, true, source, std::string()});
    pump();
}

void ClipboardSender::on_drained()
{
    m_waiting = false;
    pump();
}

void ClipboardSender::clear()
{
    m_queue.clear();
}

void ClipboardSender::pump()
{
    while (!m_queue.empty()) {
        if (m_stream->getOutputSize() >= kLowWater) {
            // continue once it went out
            if (!m_waiting) {
                m_waiting = true;
                m_stream->notifyWhenDrained();
            }
            return;
        }
        bool done = false;
        write_next(m_queue.front(), done);
        if (done) {
            m_queue.pop_front();
        }
    }
}

void ClipboardSender::write_next(Item& item, bool& done)
{
    if (item.m_mirror) {
        m_write(ClipboardChunk::mirror(item.m_id, item.m_sequence, item.m_source));
        done = true;
        return;
    }

    if (!item.m_started) {
        m_write(ClipboardChunk::start(item.m_id, item.m_sequence, item.m_data.size()));
        item.m_started = true;
        return;
    }

    if (item.m_offset < item.m_data.size()) {
        const std::size_t size = (std::min)(kChunkSize, item.m_data.size() - item.m_offset);
        m_write(ClipboardChunk::data(item.m_id, item.m_sequence,
                                     item.m_data.substr(item.m_offset, size)));
        item.m_offset += size;
        return;
    }

    m_write(ClipboardChunk::end(item.m_id, item.m_sequence));
    LOG_DEBUG("sent clipboard %d size=%zu", item.m_id, item.m_data.size());
    done = true;
}

} // namespace qvkvm
