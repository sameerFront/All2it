# Third-party components in All2it packages

All2it itself is under the MIT License (see `LICENSE`).

| Component | Where | License |
|---|---|---|
| Qt 6.8, on Windows for ARM 6.9 (Core, Gui, Widgets, Network, Pdf and their plugins) | separate shared libraries next to the program | GNU LGPL 3.0 (`LGPL-3.0.txt`, which refers to `GPL-3.0.txt`) |
| PDFium | inside the Qt Pdf library | BSD 3-Clause (below) and Apache 2.0 (`Apache-2.0.txt`) |
| SQLite | Windows: part of the system. Linux and macOS: system or bundled library | Public domain |
| Microsoft Visual C++ runtime (Windows only) | shared libraries next to the program | Microsoft redistributable terms |
| ONNX Runtime 1.22 | separate shared library next to the program | MIT (`ONNXRuntime-MIT.txt`, further components in `ONNXRuntime-ThirdPartyNotices.txt`) |
| multilingual-e5-small | not in any package; downloaded on request | MIT |
| GoogleTest | tests only, not in any package | BSD 3-Clause |

Qt is linked dynamically. You may replace the Qt libraries with your own build of the same version.
The Qt source code is available at <https://download.qt.io/archive/qt/6.8/6.8.3/>
(Windows on ARM: <https://download.qt.io/archive/qt/6.9/6.9.3/>). Qt contains further third-party
code (FreeType, HarfBuzz, libpng, zlib, PCRE2 and others). The complete list with license texts is published at
<https://doc.qt.io/qt-6.8/licenses-used-in-qt.html> and <https://doc.qt.io/qt-6.8/qtpdf-licensing.html>.

## PDFium (BSD 3-Clause)

Copyright 2014 The PDFium Authors

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
following conditions are met:

* Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
* Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
  disclaimer in the documentation and/or other materials provided with the distribution.
* Neither the name of Google LLC nor the names of its contributors may be used to endorse or promote products derived from
  this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF
USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
