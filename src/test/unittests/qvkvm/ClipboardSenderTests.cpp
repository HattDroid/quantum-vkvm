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
#include "qvkvm/protocol_types.h"
#include "io/IStream.h"
#include "base/EventTarget.h"

#include <gtest/gtest.h>

#include <vector>

namespace qvkvm {

namespace {

// pretends to hold what is written until drain() is called
class FakeStream : public IStream, public EventTarget {
public:
    void close() override {}
    std::uint32_t read(void*, std::uint32_t) override { return 0; }
    void write(const void*, std::uint32_t n) override { pending += n; }
    void flush() override {}
    void shutdownInput() override {}
    void shutdownOutput() override {}
    const EventTarget* get_event_target() const override { return this; }
    bool isReady() const override { return false; }
    std::uint32_t getSize() const override { return 0; }
    std::uint32_t getOutputSize() const override { return pending; }
    void notifyWhenDrained() override { ++drainRequests; }

    std::uint32_t pending = 0;
    int drainRequests = 0;
};

struct Fixture {
    FakeStream stream;
    std::vector<ClipboardChunk> sent;
    ClipboardSender sender{&stream, [this](const ClipboardChunk& chunk) {
        sent.push_back(chunk);
        stream.write(nullptr, static_cast<std::uint32_t>(chunk.data_.size() + 16));
    }};

    // the stream sends everything, as often as needed
    void drainAll()
    {
        for (int i = 0; i < 1000 && stream.drainRequests > 0; ++i) {
            stream.pending = 0;
            stream.drainRequests = 0;
            sender.on_drained();
        }
    }

    std::string received(ClipboardID id) const
    {
        std::string data;
        for (const auto& chunk : sent) {
            if (chunk.id_ == id && chunk.mark_ == kDataStart) {
                data.clear();
            } else if (chunk.id_ == id && chunk.mark_ == kDataChunk) {
                data += chunk.data_;
            }
        }
        return data;
    }
};

} // namespace

TEST(ClipboardSenderTests, small_clipboard_is_sent_at_once)
{
    Fixture f;
    f.sender.send(kClipboardClipboard, 3, "hello");

    ASSERT_EQ(3u, f.sent.size());
    EXPECT_EQ(kDataStart, f.sent[0].mark_);
    EXPECT_EQ("5", f.sent[0].data_);
    EXPECT_EQ(kDataChunk, f.sent[1].mark_);
    EXPECT_EQ("hello", f.sent[1].data_);
    EXPECT_EQ(kDataEnd, f.sent[2].mark_);
    EXPECT_EQ(3u, f.sent[2].sequence_);
}

TEST(ClipboardSenderTests, large_clipboard_waits_for_the_stream)
{
    Fixture f;
    const std::string data(200 * 1024, 'x');
    f.sender.send(kClipboardClipboard, 0, data);

    // the start and one chunk fill the stream: then it waits
    EXPECT_EQ(2u, f.sent.size());
    EXPECT_EQ(1, f.stream.drainRequests);

    f.drainAll();
    EXPECT_EQ(kDataEnd, f.sent.back().mark_);
    EXPECT_EQ(data, f.received(kClipboardClipboard));
}

TEST(ClipboardSenderTests, newer_clipboard_starts_over)
{
    Fixture f;
    f.sender.send(kClipboardClipboard, 0, std::string(200 * 1024, 'a'));
    f.sender.send(kClipboardClipboard, 0, std::string(100 * 1024, 'b'));
    f.drainAll();

    EXPECT_EQ(std::string(100 * 1024, 'b'), f.received(kClipboardClipboard));
    int ends = 0;
    for (const auto& chunk : f.sent) {
        ends += (chunk.mark_ == kDataEnd);
    }
    EXPECT_EQ(1, ends);
}

TEST(ClipboardSenderTests, mirror_comes_after_its_source)
{
    Fixture f;
    f.sender.send(kClipboardClipboard, 0, std::string(100 * 1024, 'a'));
    f.sender.mirror(kClipboardSelection, 0, kClipboardClipboard);
    f.drainAll();

    ASSERT_FALSE(f.sent.empty());
    EXPECT_EQ(kDataMirror, f.sent.back().mark_);
    EXPECT_EQ(kClipboardSelection, f.sent.back().id_);
}

TEST(ClipboardSenderTests, clear_drops_the_rest)
{
    Fixture f;
    f.sender.send(kClipboardClipboard, 0, std::string(200 * 1024, 'a'));
    const std::size_t before = f.sent.size();
    f.sender.clear();
    f.drainAll();
    EXPECT_EQ(before, f.sent.size());
}

} // namespace qvkvm
