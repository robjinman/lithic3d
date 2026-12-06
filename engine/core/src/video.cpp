#include "lithic3d/video.hpp"
#include "lithic3d/renderables.hpp"
#include "lithic3d/thread.hpp"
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

using render::VideoFrame;

namespace
{

struct OggStream
{
  ogg_stream_state state{};

  ~OggStream()
  {
    ogg_stream_clear(&state);
  }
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

    void play(bool loop) override;
    void stop() override;
    void restart() override;

    ~TheoraVideo() override;

  private:
    std::vector<char> m_data;
    VideoFrame m_currentFrame{};
    std::vector<char> m_frameBuffer;
    bool m_playing = false;
    bool m_repeats = false;
    size_t m_cursor = 0;
    ogg_sync_state m_oggState;
    OggStreamPtr m_oggStream;
    TheoraStreamPtr m_theoraStream;
    uint32_t m_ticksPerFrame = 0;
    uint32_t m_tick = 0;
    Thread m_thread;
    std::atomic<bool> m_frameReady = false;

    // Worker thread
    //
    bool finished() const;
    int getNextPage(ogg_page& page);
    bool getNextPageForStream(int streamNumber, ogg_page& page);
    void getNextTheoraPacket(ogg_packet& packet);
    void decodeTheoraHeader();
    bool decodeTheoraPacket(ogg_packet& packet);

    // Main thread
    //
    void retrieveFrame();
    void cleanUp();
    void initialise();
};

TheoraVideo::TheoraVideo(const std::vector<char>& data)
{
  m_data = data;

  m_oggStream = std::make_unique<OggStream>();
  m_theoraStream = std::make_unique<TheoraStream>();

  initialise();
}

void TheoraVideo::cleanUp()
{
  th_decode_free(m_theoraStream->ctx);
  ogg_stream_reset(&m_oggStream->state);
  ogg_sync_clear(&m_oggState);
}

void TheoraVideo::initialise()
{
  OGG_CHECK(0, ogg_sync_init(&m_oggState), "Failed to initialise ogg bitstream");

  th_info_init(&m_theoraStream->info);
  th_comment_init(&m_theoraStream->comment);

  ogg_page page;
  ogg_sync_pageout(&m_oggState, &page);

  decodeTheoraHeader();

  float numerator = static_cast<float>(m_theoraStream->info.fps_numerator);
  float denominator = static_cast<float>(m_theoraStream->info.fps_denominator);
  uint32_t fps = static_cast<uint32_t>(0.5f + numerator / denominator);
  ASSERT(TICKS_PER_SECOND % fps == 0, "Video frame rate must be factor of TICKS_PER_SECOND");
  m_ticksPerFrame = TICKS_PER_SECOND / fps;

  ASSERT(m_theoraStream->info.pixel_fmt == TH_PF_420, "Pixel format not supported");

  m_thread.run<void>([this]() {
    decodeTheoraPacket(m_theoraStream->packet);
    m_frameReady = true;
  }).wait();
}

void TheoraVideo::play(bool loop)
{
  m_playing = true;
  m_repeats = loop;
}

void TheoraVideo::stop()
{
  m_playing = false;
}

void TheoraVideo::restart()
{
  m_thread.waitAll();

  cleanUp();

  m_cursor = 0;
  m_frameReady = false;
  m_tick = 0;

  initialise();
}

bool TheoraVideo::finished() const
{
  return m_cursor == m_data.size();
}

int TheoraVideo::getNextPage(ogg_page& page)
{
  assert(!finished());

  while (true) {
    size_t chunkSize = 4096;
    char* buffer = ogg_sync_buffer(&m_oggState, chunkSize);

    size_t n = std::min(chunkSize, m_data.size() - m_cursor);
    memcpy(buffer, m_data.data() + m_cursor, n);
    m_cursor += n;

    OGG_CHECK(0, ogg_sync_wrote(&m_oggState, n), "Failed to write buffer");

    int result = ogg_sync_pageout(&m_oggState, &page);
    ASSERT(result != -1, "Error constructing page");

    if (result == 1) {
      return ogg_page_serialno(&page);
    }
  }
}

bool TheoraVideo::getNextPageForStream(int streamNumber, ogg_page& page)
{
  while (getNextPage(page) != streamNumber) {
    if (finished()) {
      return false;
    }
  }

  return true;
}

void TheoraVideo::getNextTheoraPacket(ogg_packet& packet)
{
  while (!finished()) {
    int result = ogg_stream_packetout(&m_oggStream->state, &packet);
    ASSERT(result != -1, "Error reading packet from stream");

    if (result == 1) {
      break;
    }

    // If packet is incomplete, fetch more data and try again
    if (result == 0) {
      ogg_page page;
      getNextPageForStream(m_theoraStream->streamNumber, page);
      OGG_CHECK(0, ogg_stream_pagein(&m_oggStream->state, &page), "Failed to submit page");
    }
  }
}

void TheoraVideo::decodeTheoraHeader()
{
  std::unordered_map<int, OggStreamPtr> streams;

  while (true) {
    ogg_page page;
    getNextPage(page);

    int serial = ogg_page_serialno(&page);
    if (m_theoraStream->streamNumber != -1 && m_theoraStream->streamNumber != serial) {
      continue;
    }

    auto i = streams.find(serial);

    if (i == streams.end()) {
      i = streams.insert({ serial, std::make_unique<OggStream>() }).first;
      auto& stream = *i->second;

      ASSERT(ogg_page_bos(&page), "Expected beginning of stream");
      OGG_CHECK(0, ogg_stream_init(&stream.state, serial), "Failed to initialise stream");
    }

    auto& stream = *i->second;

    OGG_CHECK(0, ogg_stream_pagein(&stream.state, &page), "Failed to submit page");

    // If packet is incomplete, fetch more data and try again
    int result = ogg_stream_packetout(&stream.state, &m_theoraStream->packet);
    if (result == -1) {
      continue;
    }

    if (result == 0) {
      continue;
    }

    result = th_decode_headerin(&m_theoraStream->info, &m_theoraStream->comment,
      &m_theoraStream->setup, &m_theoraStream->packet);

    if (result > 0) {       // Header packet
      m_theoraStream->streamNumber = serial;
    }
    else if (result == 0) { // First data packet
      m_oggStream = std::move(i->second);
      m_theoraStream->ctx = th_decode_alloc(&m_theoraStream->info, m_theoraStream->setup);
      assert(&m_theoraStream->ctx != nullptr);

      break;
    }
  }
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
  if (!m_playing) {
    if (m_repeats) {
      restart();
      m_playing = true;
    }
    else {
      return false;
    }
  }

  ++m_tick;

  if (m_frameReady && m_tick >= m_ticksPerFrame) {
    retrieveFrame();
    m_frameReady = false;
    m_tick = 0;

    if (!finished()) {
      m_thread.run<void>([this]() {
        while (!finished()) {
          getNextTheoraPacket(m_theoraStream->packet);

          if (decodeTheoraPacket(m_theoraStream->packet)) {
            m_frameReady = true;
            break;
          }
        }
      });
    }
    else {
      m_playing = false;
    }

    return true;
  }

  return false;
}

const VideoFrame& TheoraVideo::currentFrame() const
{
  return m_currentFrame;
}

TheoraVideo::~TheoraVideo()
{
  th_decode_free(m_theoraStream->ctx);
}

} // namespace

VideoPtr loadVideo(const std::vector<char>& data)
{
  return std::make_unique<TheoraVideo>(data);
}

} // namespace lithic3d
