# Third-party notices

The component's [LICENSE](LICENSE) covers original ESP-VISION code. It does not replace the licenses of bundled sources. Original file headers remain authoritative, including notices embedded within a source file. Retain them when redistributing this package.

| Source | Location | License and provenance |
| --- | --- | --- |
| OpenMV image algorithms and compatibility tables | `src/backends/imlib/third_party` | MIT headers, except the AprilTag and embedded quirc notices below; native changes are recorded in `src/backends/imlib/third_party/README.native.md`. |
| Native blob adapter | `src/task/image_blobs.c`, `src/backends/imlib/task/image_blobs.c` | OpenMV MIT permission notice retained in full. |
| AprilTag | `src/backends/imlib/third_party/upstream/apriltag.c` | BSD-2-Clause, Regents of the University of Michigan. |
| quirc within the OpenMV QR adapter | `src/backends/imlib/third_party/upstream/qrcode.c` | ISC notice for Daniel Beer's embedded QR recognizer; the surrounding adapter retains OpenMV MIT. |
| ZXing-C++ 3.0.2 | `src/backends/zxing/third_party/zxing-cpp` | Apache-2.0, pinned revision `8dd1cf5c4fd6fb6211bb96713db926ac6f2cf825`; full license in that directory. |
| libzueci 1.0.1 | `src/backends/zxing/third_party/zxing-cpp/core/src/libzueci` | BSD-3-Clause per each file's SPDX identifier; also retains the embedded UTF-8 decoder permission notice. |
| ESP-DL schema declarations | `src/backends/esp_dl/third_party/espdl_schema` | MIT; package license, schema hash and generation instructions are retained there. |
| FlatBuffers C++ headers 25.9.23 | `src/backends/esp_dl/third_party/espdl_schema/flatbuffers` | Apache-2.0; the header subset and its license are copied from `espressif/esp-tflite-micro` 1.3.7. |

The ESP-DL 3.3.13 (MIT) and esp-tflite-micro 1.3.7 (Apache-2.0) packages are declared dependencies, not included archives. Their transitive dependencies retain their own license files; retain the selected dependencies' notices when distributing a complete application. Model weights and external datasets are not included in this package.

When PNG decoding is enabled, Component Manager obtains `espressif/libpng` 1.6.59~1 and `espressif/zlib` 1.4.0 separately. Their upstream libpng and zlib licenses and Espressif's Apache-2.0 wrapper notices apply; the dependency sources are not bundled in this component archive. Firmware distributions must include the notices and license texts for the actual linked inputs, including `libpng/LICENSE` and zlib's `LICENSE` from those resolved packages.

The build applies SHA-locked, temporary source adaptations to esp-tflite-micro 1.3.7 for safe arena-allocation failure handling. Generated copies preserve the upstream Apache-2.0 notices; the adaptation files in this component are Apache-2.0 and do not vendor the dependency source.

The build keeps `OMV_NO_GPL=1`. The distribution excludes ZXing's test images, wrappers, examples and libzint writer sources. Source headers also retain individual attribution for compatibility tables, Ralph Hempel's UMM declarations, and the JPEG writer's public-domain origin.

## OpenMV MIT notice

Representative full notice from the bundled imlib declarations (individual files retain their own dates and holders):

```text
SPDX-License-Identifier: MIT

Copyright (C) 2013-2024 OpenMV, LLC.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

Image processing library.
```

## AprilTag BSD-2-Clause notice

```text
Copyright (C) 2013-2016, The Regents of The University of Michigan.

This software was developed in the APRIL Robotics Lab under the
direction of Edwin Olson, ebolson@umich.edu. This software may be
available under alternative licensing terms; contact the address above.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## Embedded quirc ISC notice

```text
quirc -- QR-code recognition library
Copyright (C) 2010-2012 Daniel Beer <dlbeer@gmail.com>

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

## libzueci BSD-3-Clause

The bundled files identify BSD-3-Clause and Copyright (C) 2022 gitlost. The corresponding license terms are reproduced here:

```text
Copyright (C) 2022 gitlost

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### Embedded UTF-8 decoder permission notice

```text
Copyright (c) 2008-2009 Bjoern Hoehrmann <bjoern@hoehrmann.de>

        Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
        documentation files (the "Software"), to deal in the Software without restriction, including without
        limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the
        Software, and to permit persons to whom the Software is furnished to do so, subject to the following
        conditions:

        The above copyright notice and this permission notice shall be included in all copies or substantial portions
        of the Software.

        See https://bjoern.hoehrmann.de/utf-8/decoder/dfa/ for details.
```
