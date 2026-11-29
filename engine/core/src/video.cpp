#include "lithic3d/video.hpp"
#include <ogg/ogg.h>
#include <theora/theora.h>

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
    std::vector<char> m_currentFrame;
};

TheoraVideo::TheoraVideo(const std::vector<char>& data)
{
  // TODO

  m_resolution = { 300, 200 };
  m_currentFrame.resize(m_resolution[0] * m_resolution[1] * 4);

  for (size_t i = 0; i < m_resolution[0] * m_resolution[1]; ++i) {
    m_currentFrame[4 * i + 0] = 255;
    m_currentFrame[4 * i + 1] = 0;
    m_currentFrame[4 * i + 2] = 0;
    m_currentFrame[4 * i + 3] = 255;
  }
}

Vec2i TheoraVideo::resolution() const
{
  return m_resolution;
}

bool TheoraVideo::tick()
{
  // TODO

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
