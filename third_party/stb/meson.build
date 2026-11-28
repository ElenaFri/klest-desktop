# Vendored stb_image — a single-header image loader (see README.md).
#
# Built as an isolated static library with warnings silenced so Klest's strict
# -Werror never trips on third-party code (same pattern as tomlc17/font8x8).
# Only the PNG decoder is compiled in (see stb_image.c).

stb_image_lib = static_library(
    'stb_image',
    'stb_image.c',
    override_options: ['werror=false', 'warning_level=0'],
)

stb_image_dep = declare_dependency(
    link_with: stb_image_lib,
    include_directories: include_directories('.'),
)
