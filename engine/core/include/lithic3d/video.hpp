#pragma once

#include "math.hpp"
#include <memory>

namespace lithic3d
{

namespace render { struct VideoFrame; }

class Video
{
  public:
    virtual Vec2u resolution() const = 0;
    // Returns true if a new frame is ready
    virtual bool tick() = 0;
    virtual const render::VideoFrame& currentFrame() const = 0;

    virtual void play(bool loop) = 0;
    virtual void stop() = 0;
    virtual void restart() = 0;

    virtual ~Video() = default;
};

using VideoPtr = std::unique_ptr<Video>;

VideoPtr loadVideo(const std::vector<char>& data);

} // namespace lithic3d
