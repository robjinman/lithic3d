#pragma once

#include "math.hpp"
#include <memory>

namespace lithic3d
{

class Video
{
  public:
    virtual Vec2i resolution() const = 0;
    virtual bool tick() = 0;
    virtual const char* currentFrame() const = 0;

    virtual ~Video() = default;
};

using VideoPtr = std::unique_ptr<Video>;

VideoPtr loadVideo(const std::vector<char>& data);

} // namespace lithic3d
