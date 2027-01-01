# Third-party notices

w98 is released under the [MIT License](LICENSE). It includes or uses the following work by others.

## pl_mpeg

`src/media/pl_mpeg.h`. MPEG-1 video and MP2 audio decoder by Dominic Szablewski, https://github.com/phoboslab/pl_mpeg.
Its MP2 decoder is based on kjmp2 by Martin J. Fiedler. Licensed under the MIT License.

```
MIT License

Copyright (c) Dominic Szablewski

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## ArtCNN

`models/ArtCNN_C4F16.onnx` is the model used by the AI upscaler, from https://github.com/Artoriuz/ArtCNN.
`tools/pack` copies it into packages. Licensed under the MIT License.

```
MIT License

Copyright (c) 2024 João Chrisóstomo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Modern DOS fonts

`src/dos/dvga_font.cpp` holds CP437 bitmaps rasterized from the "Modern DOS" 8x16, 8x14 and 8x8 fonts by Jayvee Enaguas,
dedicated to the public domain under [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).

## Interface tables generated from Wine

The following tables of API names, ordinals, argument counts, constants and method slots were generated from the
`.spec` files and headers of the [Wine project](https://www.winehq.org/):

- `src/apispec.inc`: Win32 export names, ordinals and argument counts
- `src/win32/stubs.cpp`: argument counts of stubbed exports
- `src/win16/core16_spec.inc`: 16-bit export names, ordinals and signatures
- `src/ui/consts.h`: Win32 constants from `winuser.h` and `commctrl.h`
- `src/gl/glattr.cpp` and `src/gl/glstubs.h`: OpenGL entry points from `src/apispec.inc`
- `tests/d3d/slots.h`: DirectDraw and Direct3D method slots from `ddraw.h` and `d3d.h`

Wine is Copyright (C) the Wine project and is licensed under the GNU Lesser General Public License, version 2.1 or later
(https://gitlab.winehq.org/wine/wine/-/blob/master/LICENSE). These tables record interface facts only; w98's
implementations of those interfaces are its own.
