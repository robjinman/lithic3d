#include "lithic3d/video.hpp"
#include "lithic3d/renderables.hpp"
#include "lithic3d/thread.hpp"
#include <ogg/ogg.h>
#include <theora/codec.h>
#include <theora/theoradec.h>
#include <unordered_map>
#include <iostream> // TODO

#define OGG_CHECK(expected, fnCall, msg) \
  { \
    int MAC_code = fnCall; \
    if (MAC_code != expected) { \
      EXCEPTION(msg << " (result: " << MAC_code << ")"); \
    } \
  }

namespace lithic3d
{

using render::VideoFrame;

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
  int streamNumber = -1;
  ogg_packet packet;
  th_ycbcr_buffer buffer;
};

using TheoraStreamPtr = std::unique_ptr<TheoraStream>;

class TheoraVideo : public Video
{
  public:
    explicit TheoraVideo(const std::vector<char>& data);

    bool tick() override;
    const VideoFrame& currentFrame() const override;
    Vec2u resolution() const override;

  private:
    std::vector<char> m_data;
    VideoFrame m_currentFrame{};
    std::vector<char> m_frameBuffer;
    size_t m_cursor = 0;
    ogg_sync_state m_oggState;
    std::unordered_map<int, OggStreamPtr> m_oggStreams; // TODO: Only keep the theora stream
    TheoraStreamPtr m_theoraStream;
    Thread m_thread;
    std::atomic<bool> m_frameReady = false;

    // Worker thread
    //
    bool finished() const;
    int getNextPage(ogg_page& page);
    int getNextPacket(ogg_packet& packet);
    void decodeTheoraHeader();
    bool decodeTheoraPacket(ogg_packet& packet);

    // Main thread
    //
    void retrieveFrame();
};

TheoraVideo::TheoraVideo(const std::vector<char>& data)
{
  m_data = data;

  OGG_CHECK(0, ogg_sync_init(&m_oggState), "Failed to initialise ogg bitstream");

  m_theoraStream = std::make_unique<TheoraStream>();

  th_info_init(&m_theoraStream->info);
  th_comment_init(&m_theoraStream->comment);

  decodeTheoraHeader();

  ASSERT(m_theoraStream->info.pixel_fmt == TH_PF_420, "Pixel format not supported");

  m_thread.run<void>([this]() {
    decodeTheoraPacket(m_theoraStream->packet);
    m_frameReady = true;
  });
}

bool TheoraVideo::finished() const
{
  return m_cursor == m_data.size();
}

int TheoraVideo::getNextPage(ogg_page& page)
{
  assert(!finished());

  while (ogg_sync_pageout(&m_oggState, &page) != 1) {
    size_t chunkSize = 4096;
    char* buffer = ogg_sync_buffer(&m_oggState, chunkSize);

    size_t n = std::min(chunkSize, m_data.size() - m_cursor);
    memcpy(buffer, m_data.data() + m_cursor, n);
    m_cursor += n;

    OGG_CHECK(0, ogg_sync_wrote(&m_oggState, n), "Failed to write buffer");

    if (m_cursor == m_data.size()) {
      ASSERT(ogg_sync_pageout(&m_oggState, &page) == 1, "Error constructing final page");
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

void TheoraVideo::decodeTheoraHeader()
{
  while (!finished()) {
    int streamNumber = getNextPacket(m_theoraStream->packet);

    int result = th_decode_headerin(&m_theoraStream->info, &m_theoraStream->comment,
      &m_theoraStream->setup, &m_theoraStream->packet);

    // First data packet
    if (result == 0) {
      m_theoraStream->ctx = th_decode_alloc(&m_theoraStream->info, m_theoraStream->setup);
      assert(&m_theoraStream->ctx != nullptr);

      m_theoraStream->streamNumber = streamNumber;
      break;
    }
  }

  assert(m_theoraStream->streamNumber != -1);
}

bool TheoraVideo::decodeTheoraPacket(ogg_packet& packet)
{
  ogg_int64_t granulePos = -1;
  int result = th_decode_packetin(m_theoraStream->ctx, &packet, &granulePos);

  if (result == 0) {
    result = th_decode_ycbcr_out(m_theoraStream->ctx, m_theoraStream->buffer);
    assert(result == 0);

    return true;
  }

  return false;
}

Vec2u TheoraVideo::resolution() const
{
  return {
    m_theoraStream->info.frame_width,
    m_theoraStream->info.frame_height
  };
}

void TheoraVideo::retrieveFrame()
{
  auto& planes = m_theoraStream->buffer;

  uint32_t ySize = planes[0].stride * planes[0].height;
  uint32_t cbSize = planes[1].stride * planes[1].height;
  uint32_t crSize = planes[2].stride * planes[2].height;

  m_frameBuffer.resize(ySize + cbSize + crSize);

  std::memcpy(m_frameBuffer.data(), planes[0].data, ySize);
  std::memcpy(m_frameBuffer.data() + ySize, planes[1].data, cbSize);
  std::memcpy(m_frameBuffer.data() + ySize + cbSize, planes[2].data, crSize);

  m_currentFrame = {
    .y = {
      .stride = planes[0].stride,
      .data = m_frameBuffer.data()
    },
    .cb = {
      .stride = planes[1].stride,
      .data = m_frameBuffer.data() + ySize
    },
    .cr = {
      .stride = planes[2].stride,
      .data = m_frameBuffer.data() + ySize + cbSize
    }
  };
}

bool TheoraVideo::tick()
{
  if (m_frameReady) {
    retrieveFrame();
    m_frameReady = false;

    m_thread.run<void>([this]() {
      while (true) {
        if (getNextPacket(m_theoraStream->packet) == m_theoraStream->streamNumber) {
          if (decodeTheoraPacket(m_theoraStream->packet)) {
            m_frameReady = true;
            break;
          }
        }
      }
    });

    std::cout << "Ready!\n";
    return true;
  }

  std::cout << "Not ready\n";
  return false;
}

const VideoFrame& TheoraVideo::currentFrame() const
{
  return m_currentFrame;
}

} // namespace

VideoPtr loadVideo(const std::vector<char>& data)
{
  return std::make_unique<TheoraVideo>(data);
}

} // namespace lithic3d
