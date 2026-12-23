#version 450
#extension GL_ARB_separate_shader_objects : enable

#include "common.glsl"
#include "fragment/effects.glsl"

#if defined(FEATURE_TEXTURE_MAPPING) || defined(FEATURE_NORMAL_MAPPING)
layout(location = 0) in vec2 inTexCoord;
#endif
layout(location = 1) in vec3 inWorldPos;
layout(location = 2) in vec3 inViewPos; // Just pass z?
layout(location = 3) in vec3 inNormal;
layout(location = 4) in vec4 inLightSpacePos[NUM_SHADOW_MAPS];
#ifdef FEATURE_NORMAL_MAPPING
layout(location = 7) in vec3 inTangent;
layout(location = 8) in vec3 inBitangent;
#endif

#ifdef FEATURE_LIGHTING
#include "fragment/lighting.glsl"
#endif
#ifdef FEATURE_MATERIALS
#include "fragment/materials.glsl"
#endif

#ifndef RENDER_PASS_SHADOW
layout(location = 0) out vec4 outColour;
#endif

layout(push_constant) uniform PushConstants
{
  layout(offset = 80) vec4 colour;
} constants;

vec4 computeTexelFromSplats()
{
  vec4 splat = texture(splatMapSampler, inTexCoord);
  vec2 worldPos = inWorldPos.xz;
  float splatSize = 4.0 * WORLD_UNITS_PER_METRE;

  vec4 texel = splat[0] * texture(texSampler[0], worldPos / splatSize)
    + splat[1] * texture(texSampler[1], worldPos / splatSize)
    + splat[2] * texture(texSampler[2], worldPos / splatSize)
    + (1.0 - splat[3]) * texture(texSampler[3], worldPos / splatSize);

  return vec4(texel.xyz, 1);
}

vec3 computeNormalFromSplats()
{
  vec4 splat = texture(splatMapSampler, inTexCoord);
  vec2 worldPos = inWorldPos.xz;
  float splatSize = 4.0 * WORLD_UNITS_PER_METRE;

  vec4 v = splat[0] * texture(normalMapSampler[0], worldPos / splatSize)
    + splat[1] * texture(normalMapSampler[1], worldPos / splatSize)
    + splat[2] * texture(normalMapSampler[2], worldPos / splatSize)
    + (1.0 - splat[3]) * texture(normalMapSampler[3], worldPos / splatSize);

  return normalize(v.xyz * 2.0 - 1.0);
}

void main()
{
//#ifdef FEATURE_NORMAL_MAPPING
//  vec3 tangentSpaceNormal = computeNormalFromSplats();
//  mat3 tbn = mat3(inTangent, inBitangent, inNormal);
//  vec3 normal = normalize(tbn * tangentSpaceNormal);
//#else
  vec3 normal = normalize(inNormal);
//#endif

#ifdef FEATURE_LIGHTING
  vec3 light = computeLight(inWorldPos, normal, material.specular, true);
#else
  vec3 light = vec3(1, 1, 1);
#endif

#ifdef FEATURE_TEXTURE_MAPPING
  vec4 texel = computeTexelFromSplats();
#else
  vec4 texel = material.colour;
#endif
  outColour = vec4(normal, 1);// applyFog(constants.colour * vec4(light, 1) * texel, -inViewPos.z);
}
