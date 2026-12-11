Assets
======

Exporting GLTF models from Blender
----------------------------------

TODO

KTX Textures
------------

Download and install the KTX tools from https://github.com/KhronosGroup/KTX-Software/tags

Then, to convert a texture from PNG to KTX with mipmaps, run

```
    ktx create \
      --format R8G8B8A8_SRGB \
      --encode UASTC \
      --assign-tf KHR_DF_TRANSFER_SRGB \
      --generate-mipmap \
      ./file.png ./file.ktx2
```

And for normal maps, run

```
    ktx create \
      --format R8G8B8A8_UNORM \
      --assign-primaries none \
      --encode UASTC \
      --assign-tf KHR_DF_TRANSFER_LINEAR \
      --generate-mipmap \
      ./file.png ./file.ktx2
```
