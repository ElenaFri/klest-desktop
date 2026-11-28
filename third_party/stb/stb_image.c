/*
 * Single translation unit that compiles the vendored stb_image
 * implementation. Only the PNG decoder is enabled (STBI_ONLY_PNG): Klest reads
 * PNG wallpapers and keeps the binary lean. STBI_NO_STDIO is deliberately left
 * unset so callers can use stbi_load() on a path.
 */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR

#include "stb_image.h"
