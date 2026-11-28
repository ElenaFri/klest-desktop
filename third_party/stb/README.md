# Vendored stb_image

A single-header image decoder, used by `klest-background` to load PNG wallpapers
without pulling in a system image library.

- **Upstream:** https://github.com/nothings/stb (`stb_image.h`, v2.34)
- **Author:** Sean Barrett and contributors.
- **License:** Public Domain (or MIT, at your option — see the bottom of
  `stb_image.h`).

`stb_image.h` is vendored verbatim from upstream. The implementation is
compiled from a small companion `stb_image.c` translation unit that defines
`STB_IMAGE_IMPLEMENTATION` and restricts the decoder to PNG (`STBI_ONLY_PNG`),
keeping the component lean. It builds as an isolated static library with
warnings silenced, like `tomlc17` and `font8x8`, so Klest's own strict
`-Werror` never trips on third-party code.
