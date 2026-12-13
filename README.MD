# ⚠️ Patent Update ⚠️

**You don't need to worry about the patent anymore!**  
**See why in [the patent section](#patent) below.**

# Presentation

This is a toy/experimental project showing off how to get started rendering glyphs with Eric Lengyel's Slug algorithm on both CPUs and GPUs. This old project was a quick prototype to evaluate the rendering algorithm. I've made it public in the hope it could serve as a useful learning resource.

I recommend reading at least the slides linked in the [references](#references) section before any of the code.

## Requirements

* CMake 3.24 or later
* A C++11 compiler (GCC, Clang or Visual C++)
* Git (dependencies are fetched at configure time)
* [Slang](https://github.com/shader-slang/slang) shader compiler (`slangc`) for the hardware renderer
* A GPU supported by the SDL3 GPU API (Vulkan, Direct3D 12 or Metal) for the hardware renderer

On Linux, SDL 3 needs the usual X11/Wayland development packages to build.

## Building

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The executables are written to `build/bin`.

The Makefile wraps the build and runs the renderers on a font (the system sans-serif font by default). Output goes to `build/out`.

```sh
make run-sw  FONT=path/to/font.ttf RANGE=65,90 RES=512,512
make run-gpu FONT=path/to/font.ttf TEXT=Hello
```

SDL 3 is downloaded and built automatically through CMake's FetchContent. The stb headers live in `vendor/stb`.

The hardware renderer's shaders are written in Slang and compiled at build time with `slangc`. If `slangc` is not installed, CMake prints a warning and skips the hardware renderer.

| CMake option | Default | Effect |
| -- | -- | -- |
| CLUG_SHADERS_MSL | ON for Apple | Build Metal shaders |
| CLUG_SHADERS_DXIL | ON for Windows | Build DXIL shaders (Direct3D 12) |

SPIR-V shaders are always built.

## Project breakdown

| Sub-project | Purpose |
| -- | -- |
| Font generator | Reads a .ttf TrueType font file and outputs a .sluggish file |
| Software renderer | Reads a .sluggish file and outputs a .tga image per specified code point |
| Hardware renderer | Reads a .sluggish file and renders up to 6 specified glyphs using the SDL3 GPU API |

| Feature | Support |
| -- | -- |
| Curves texture (FP32) | YES |
| Bands texture (U16) | YES |
| Cutting glyphs into bands (performance) | YES |
| Sorting curves (performance) | YES |
| High-quality implementation of anything | NO |
| High performance | NO |
| 16-bit floating point encoding | NO |
| Data de-duplication and compression | NO |
| Text layouting | NO |
| Colored shapes | NO |
| Adaptive super-sampling | NO |
| Gamma correction | NO |
| Bounding polygons | NO |

The goal was to keep things pretty simple while still not having *awful* performance. For instance, cutting the glyphs into bands has been implemented because it's simple and improves performance *massively*.

## References

To learn more about how the Slug algorithm works, refer to:  
**GPU-Centered Font Rendering Directly from Glyph Outlines** by Eric Lengyel  
Journal of Computer Graphics Techniques (JCGT), vol. 6, no. 2, 31-47, 2017  
Paper: <http://jcgt.org/published/0006/02/02>  
Slides: <http://terathon.com/i3d2018_lengyel.pdf>

Eric Lengyel's 2019 article about **dynamic glyph dilation**:  
<https://terathon.com/blog/glyph-dilation.html>

Eric Lengyel's 2026 open sourced implementations of the **vertex and pixel shaders**:  
<https://github.com/EricLengyel/Slug>

Eric Lengyel's 2026 article about **rendering improvements**:  
<https://terathon.com/blog/decade-slug.html>  

The changes are:

* added dynamic glyph dilation
* removed adaptive supersampling
* removed band split optimization

## Licenses

| Project/File | License(s) | License File(s) |
| -- | -- | -- |
| This project | Unlicense (public domain) | UNLICENSE.MD |
| SDL 3 | zlib | Fetched: LICENSE.txt |
| stb_truetype.h | Pick-a-license:<br>Unlicense (public domain)<br>MIT | vendor/stb/stb_truetype.h |
| stb_image_write.h | Pick-a-license:<br>Unlicense (public domain)<br>MIT | vendor/stb/stb_image_write.h |

## Patent

As of March 17 2026, Eric Lengyel announced that he is "permanently and irrevocably dedicating the Slug patent to the public domain". He also wrote that "anybody can freely implement the Slug algorithm from this day forward without a license for whatever purpose they want, and they don’t need to worry about infringing upon any intellectual property rights." For more details on the legalese of that change, refer to:  
<https://terathon.com/blog/decade-slug.html>

Patent: <https://patents.google.com/patent/US10373352B1>

History:

* 2018-02-01: application filed
* 2019-08-06: application granted
* 2026-03-17: form SB/43 filed
