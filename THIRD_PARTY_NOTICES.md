# Third-Party Notices

`LiteWinTools` (`LiteSnip.exe` and `LitePhotos.exe`) is authored in native C++20 against the Windows 11 SDK and is licensed under the [MIT License](LICENSE).

The standalone `LiteSnip.exe` and `LitePhotos.exe` binaries link statically against the MSVC runtime (`/MT`) and dynamically only against built-in Windows OS components.

When building from source or using the **Full Offline OCR Bundle** (`models/ocr/`), the following open-source components are included under their respective permissive licenses:

---

## 1. Microsoft ONNX Runtime (`onnxruntime_c_api.h` / `onnxruntime.dll` v1.20.1)

- **Project**: https://github.com/microsoft/onnxruntime
- **License**: MIT License
- **Usage**: Header `third_party/onnxruntime/onnxruntime_c_api.h` is used at compile time; `models/ocr/onnxruntime.dll` is dynamically loaded via `LoadLibraryW` inside the short-lived `--ocr-worker` child process when Tier B offline OCR is invoked.

```text
Copyright (c) Microsoft Corporation. All rights reserved.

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
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
```

---

## 2. PaddleOCR PP-OCRv4 Mobile ONNX Models & Dictionary (`RapidAI/RapidOCR`)

- **Upstream Projects**:
  - https://github.com/PaddlePaddle/PaddleOCR
  - https://github.com/RapidAI/RapidOCR
- **License**: Apache License 2.0
- **Files in Full Bundle (`models/ocr/`)**:
  - `ch_PP-OCRv4_det_mobile.onnx`
  - `ch_PP-OCRv4_rec_mobile.onnx`
  - `ppocr_keys_v1.txt`

```text
Copyright (c) PaddlePaddle Authors & RapidAI Contributors.
Licensed under the Apache License, Version 2.0 (the "License");
you may not use these files except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0
```
