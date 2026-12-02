#include "lithic3d/video.hpp"
#include <ogg/ogg.h>
#include <theora/codec.h>
#include <theora/theoradec.h>
#include <unordered_map>

#define OGG_CHECK(expected, fnCall, msg) \
  { \
    int MAC_code = fnCall; \
    if (MAC_code != expected) { \
      EXCEPTION(msg << " (result: " << MAC_code << ")"); \
    } \
  }

namespace lithic3d
{
namespace
{

struct OggStream
{
  ogg_stream_state state;
};

using OggStreamPtr = std::unique_ptr<OggStream>;

struct TheoraStream
{
  th_info info;
  th_comment comment;
  th_setup_info* setup = nullptr;
  th_dec_ctx* ctx = nullptr;
  int streamNumber = 0;
  ogg_packet packet;
  bool headersRead = false;
};

using TheoraStreamPtr = std::unique_ptr<TheoraStream>;

class TheoraVideo : public Video
{
  public:
    explicit TheoraVideo(const std::vector<char>& data);

    bool tick() override;
    const char* currentFrame() const override;
    Vec2u resolution() const override;

  private:
    Vec2u m_resolution;
    std::vector<char> m_data;
    uint8_t* m_currentFrame = nullptr;
    size_t m_cursor = 0;
    ogg_sync_state m_oggState;
    std::unordered_map<int, OggStreamPtr> m_oggStreams;
    TheoraStreamPtr m_theoraStream;

    bool finished() const;
    int getNextPage(ogg_page& page);
    int getNextPacket(ogg_packet& packet);
    void decodePacket(int streamNumber);
};

TheoraVideo::TheoraVideo(const std::vector<char>& data)
{
  m_data = data;

  OGG_CHECK(0, ogg_sync_init(&m_oggState), "Failed to initialise ogg bitstream");

  ogg_page page;
  ogg_sync_pageout(&m_oggState, &page); // TODO: Need this?

  m_theoraStream = std::make_unique<TheoraStream>();

  th_info_init(&m_theoraStream->info);
  th_comment_init(&m_theoraStream->comment);

  int streamNumber = 0;
  while (!m_theoraStream->headersRead) {
    streamNumber = getNextPacket(m_theoraStream->packet);
    decodePacket(streamNumber);
  }

  m_theoraStream->streamNumber = streamNumber;
}

bool TheoraVideo::finished() const
{
  return m_cursor == m_data.size();
}

int TheoraVideo::getNextPage(ogg_page& page)
{
  while (ogg_sync_pageout(&m_oggState, &page) != 1) {
    size_t chunkSize = 4096;
    char* buffer = ogg_sync_buffer(&m_oggState, chunkSize);

    size_t n = std::min(chunkSize, m_data.size() - m_cursor);
    memcpy(buffer, m_data.data() + m_cursor, n);
    m_cursor += n;

    OGG_CHECK(0, ogg_sync_wrote(&m_oggState, n), "Failed to write buffer");

    if (m_cursor == m_data.size()) {
      break;
    }
  }

  return ogg_page_serialno(&page);
}

int TheoraVideo::getNextPacket(ogg_packet& packet)
{
  int serial = 0;
  int result = 0;
  while (result == 0) {
    ogg_page page;
    serial = getNextPage(page);

    if (!m_oggStreams.contains(serial)) {
      auto i = m_oggStreams.insert({ serial, std::make_unique<OggStream>() }).first;
      auto& stream = *i->second;

      ASSERT(ogg_page_bos(&page), "Expected beginning of stream");
      OGG_CHECK(0, ogg_stream_init(&stream.state, serial), "Failed to initialise stream");
    }

    auto i = m_oggStreams.find(serial);
    auto& stream = *i->second;

    OGG_CHECK(0, ogg_stream_pagein(&stream.state, &page), "Failed to submit page");

    result = ogg_stream_packetout(&stream.state, &packet);
    ASSERT(result != -1, "Error reading packet from stream");
  }

  assert(result == 1);
  return serial;
}

void TheoraVideo::decodePacket(int streamNumber)
{
  // TODO: Move this
  if (!m_theoraStream->headersRead) {
    int result = th_decode_headerin(&m_theoraStream->info, &m_theoraStream->comment,
      &m_theoraStream->setup, &m_theoraStream->packet);

    // First data packet
    if (result == 0) {
      m_resolution = {
        m_theoraStream->info.frame_width,
        m_theoraStream->info.frame_height
      };

      m_theoraStream->ctx = th_decode_alloc(&m_theoraStream->info, m_theoraStream->setup);
      assert(&m_theoraStream->ctx != nullptr);

      m_theoraStream->headersRead = true;
    }
    else {
      return;
    }
  }

  if (streamNumber != m_theoraStream->streamNumber) {
    return;
  }

  ogg_int64_t granulePos = -1;
  int result = th_decode_packetin(m_theoraStream->ctx, &m_theoraStream->packet, &granulePos);

  if (result == 0) {
    th_ycbcr_buffer buffer;
    result = th_decode_ycbcr_out(m_theoraStream->ctx, buffer);
    assert(result == 0);

    assert(buffer->width == static_cast<int>(m_resolution[0]));
    assert(buffer->height == static_cast<int>(m_resolution[1]));

    m_currentFrame = buffer->data;
  }
}

Vec2u TheoraVideo::resolution() const
{
  return m_resolution;
}

bool TheoraVideo::tick()
{
  if (finished()) {
    return false;
  }

  ogg_packet packet;
  int streamNumber = getNextPacket(packet);

  decodePacket(streamNumber);

  return true;
}

const char* TheoraVideo::currentFrame() const
{
  return reinterpret_cast<char*>(m_currentFrame);
}

} // namespace

VideoPtr loadVideo(const std::vector<char>& data)
{
  return std::make_unique<TheoraVideo>(data);
}

} // namespace lithic3d
