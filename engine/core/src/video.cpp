#include "lithic3d/video.hpp"
#include <ogg/ogg.h>
#include <theora/theora.h>
#include <iostream> // TODO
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

class TheoraVideo : public Video
{
  public:
    explicit TheoraVideo(const std::vector<char>& data);

    bool tick() override;
    const char* currentFrame() const override;
    Vec2i resolution() const override;

  private:
    Vec2i m_resolution;
    std::vector<char> m_data;
    std::vector<char> m_currentFrame;
    size_t m_cursor = 0;
};

struct OggStream
{
  ogg_stream_state state;
};

using OggStreamPtr = std::unique_ptr<OggStream>;

TheoraVideo::TheoraVideo(const std::vector<char>& data)
{
  m_data = data;

  ogg_sync_state state;
  OGG_CHECK(0, ogg_sync_init(&state), "Failed to initialise ogg bitstream");

  auto getNextPage = [this, &state](ogg_page& page) {
    while (ogg_sync_pageout(&state, &page) != 1) {
      size_t chunkSize = 4096;
      char* buffer = ogg_sync_buffer(&state, chunkSize);

      size_t n = std::min(chunkSize, m_data.size() - m_cursor);
      memcpy(buffer, m_data.data() + m_cursor, n);
      m_cursor += n;

      OGG_CHECK(0, ogg_sync_wrote(&state, n), "Failed to write buffer");

      if (m_cursor == m_data.size()) {
        break;
      }
    }
  };

  auto finished = [this]() {
    return m_cursor == m_data.size();
  };

  std::unordered_map<int, OggStreamPtr> streams;

  auto getNextPacket = [this, &getNextPage, &streams](ogg_packet& packet) {
    int result = 0;
    while (result == 0) {
      ogg_page page;
      getNextPage(page);

      int serial = ogg_page_serialno(&page);
      std::cout << "serial = " << serial << "\n";

      if (!streams.contains(serial)) {
        auto i = streams.insert({ serial, std::make_unique<OggStream>() }).first;
        auto& stream = *i->second;

        ASSERT(ogg_page_bos(&page), "Expected beginning of stream");
        OGG_CHECK(0, ogg_stream_init(&stream.state, serial), "Failed to initialise stream");
      }

      auto i = streams.find(serial);
      auto& stream = *i->second;

      OGG_CHECK(0, ogg_stream_pagein(&stream.state, &page), "Failed to submit page");

      result = ogg_stream_packetout(&stream.state, &packet);
      ASSERT(result != -1, "Error reading packet from stream");

      if (result == 1) {
        break;
      }
    }
  };

  while (!finished()) {
    ogg_packet packet;
    getNextPacket(packet);
  }

  m_resolution = { 300, 200 };
  m_currentFrame.resize(m_resolution[0] * m_resolution[1] * 4);
}

Vec2i TheoraVideo::resolution() const
{
  return m_resolution;
}

bool TheoraVideo::tick()
{
  // TODO

  static size_t n = 0;

  for (size_t i = 0; i < m_resolution[0] * m_resolution[1]; ++i) {
    m_currentFrame[4 * i + 0] = n % 256;
    m_currentFrame[4 * i + 1] = 100;
    m_currentFrame[4 * i + 2] = 100;
    m_currentFrame[4 * i + 3] = 255;
  }

  ++n;

  return true;
}

const char* TheoraVideo::currentFrame() const
{
  return m_currentFrame.data();
}

} // namespace

VideoPtr loadVideo(const std::vector<char>& data)
{
  return std::make_unique<TheoraVideo>(data);
}

} // namespace lithic3d
