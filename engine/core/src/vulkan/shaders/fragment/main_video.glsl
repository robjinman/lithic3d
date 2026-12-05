#version 450
#extension GL_ARB_separate_shader_objects : enable

#include "common.glsl"

layout(location = 0) in vec2 inTexCoord;

layout(push_constant) uniform PushConstants
{
  layout(offset = 64) vec4 colour;
} constants;

#include "fragment/materials.glsl"

layout(location = 0) out vec4 outColour;

const mat3 ycbcrToRgbMatrix = mat3(
  1.164383,  1.164383, 1.164383,
  0.000000, -0.213249, 2.112402,
  1.792741, -0.532909, 0.000000
);

vec3 ycbcrToRgb(vec3 ycbcr)
{
  ycbcr -= vec3(0.062745, 0.501961, 0.501961);
  return clamp(ycbcrToRgbMatrix * ycbcr, 0.0, 1.0);
}

void main()
{
  vec2 uv = vec2(inTexCoord[0], 1.0 - inTexCoord[1]);

  vec3 ycbcr = vec3(
    texture(texSampler[0], uv).x,
    texture(texSampler[1], uv).x,
    texture(texSampler[2], uv).x
  );
  vec3 rgb = ycbcrToRgb(ycbcr);
  outColour = vec4(rgb, 1);
}
