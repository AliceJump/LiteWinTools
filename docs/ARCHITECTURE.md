# LiteWinTools 架构设计说明

## 1. 设计背景与内存基线

在现代 Windows 11 桌面环境中，系统自带的 UWP 截图与看图应用即使在**关闭窗口、后台挂起（Suspended）**状态下，仍长期占用可观的私有提交内存（Private Bytes）：

| 系统组件（参考基线） | 状态 | 私有内存 (Private) | 工作集 (Working Set) | 主要开销来源 |
| --- | --- | ---: | ---: | --- |
| `Microsoft.Photos.exe` | 后台挂起 | ~117.5 MB | ~2.8 MB | WinUI 3 / XAML / .NET 运行时与 PLM 挂起驻留；浏览大图时常达 250–500 MB |
| `SnippingTool.exe` | 后台挂起 | ~74.7 MB | ~9.8 MB | WinAppSDK 框架、图形管线与内置 `oneocr.dll`（~38.8 MB）加载后常驻不释放 |

`LiteWinTools` 的核心工程目标是在补齐日常与进阶高频功能的前提下，将常驻开销压缩至 **~1.5 MB 以内**，并确保所有交互窗口、GPU 纹理与深度学习 OCR 模型在用完后 **100% 物理释放归零**。

---

## 2. 总体架构（Zero-Bloat Native Win32/C++20）

项目采用纯原生 **C++20 + Win32 + Direct3D 11 / Direct2D 1.3 + DirectWrite + WIC + Media Foundation + C++/WinRT + WinHTTP + ONNX Runtime C API（动态按需加载）** 构建，划分为三个编译目标：

1. **`LiteCore.lib`（`src/core/`）**：共享核心静态库
   - `D2DContext`：D3D11 / D2D1.3 Flip-Model SwapChain、设备丢失代际追踪（`deviceGeneration_`）全窗口资源自愈、常用 `IDWriteTextFormat` 与圆头 `ID2D1StrokeStyle` 缓存、离屏渲染与硬件/WARP 自适应上下文
   - `Win11Theme` & `FluentUI` & `VectorIcons`：事件驱动深浅色主题缓存（零每帧注册表/DWM IPC 开销）、DWM 原生圆角、纯 Direct2D 几何矢量图标与轻量 UI 原语
   - `ImageCodec`：WIC 全格式解码与同目录临时文件原子保存（`MoveFileExW`）、内存压缩流直接解码（`LoadImageFromMemory`）、WebP 编码能力运行时探测、EXIF Orientation (1–8) 自动旋转、ICC 色彩空间转换、GIF/WebP 多帧内存预算控制、Direct2D SVG 载体与原生 TGA / Netpbm (PPM/PGM/PBM，含 16-bit) 编解码
   - `OcrEngine` / `OcrOnnx` / `OcrVisionApi`：后台异步可取消的共享内存跨进程调度 + `D → B → A` 三层自动回退 OCR 管线（含回退原因透传与精确词框能力标记 `hasAccurateBounds`）
   - `ClipboardUtil` / `Settings` / `MemoryGuard`：带严格边界与整型溢出校验的 PNG + `CF_DIBV5` 双格式图像剪贴板与零 COM 依赖的 `CF_HDROP` 文件剪贴板（供录屏 MP4 直粘发送）、支持跨次标注样式记忆、环境变量密钥（`LITE_OCR_API_KEY`）与按需动态加载 `crypt32.dll` 的 DPAPI 加密凭证（`dpapi:`）INI 配置、工作集主动修剪与内存探针
2. **`LiteSnip.exe`（`src/snip/`）**：极速区域/单屏/全屏截图（支持 HDR 显示器 DXGI scRGB FP16 自动色调映射）、免焦点即拷确认胶囊（`CopyFeedbackWindow`）、按需零常驻图形设置与 API 验活面板（`SettingsWindow`）、聚光自由套索、非破坏性矢量与涂抹打码标注、幽灵穿透置顶贴图、原图对照悬浮 OCR 与 H.264 录屏工具
3. **`LitePhotos.exe`（`src/photos/`）**：高帧率全格式看图、指数阻尼微动效相机、GPU 实时调色滤镜裁剪、卷帘叠对/并排双图对比（含按住空格原位 A/B 闪切）、一键送入 `LiteSnip` 标注/贴图联动与 EXIF/直方图分析器

---

## 3. 四重内存治理防线

### 3.1 单二进制多角色 + `/DELAYLOAD` 物理隔离（`LiteSnip.exe`）
- `LiteSnip.exe` 编译时对 `d3d11.dll`、`d2d1.dll`、`dxgi.dll`、`dwrite.dll`、`dwmapi.dll`、`mfplat.dll`、`mfreadwrite.dll`、`comdlg32.dll`、`ole32.dll`、`oleaut32.dll`、`winhttp.dll` 及 `api-ms-win-core-winrt-l1-1-0.dll` 启用链接器 `/DELAYLOAD`。
- `--tray` 托盘宿主仅创建隐藏消息窗口、`Shell_NotifyIconW`、`RegisterHotKey` 与超轻量 `WH_KEYBOARD_LL` 系统截图键拦截状态机，绝不触碰任何图形、编解码或 OCR 符号，并在启动及菜单交互后调用 `EmptyWorkingSet`，实测常驻私有内存稳定在 **~1.4–1.5 MB**（工作集 **~0.25 MB**）。
- 每次截图、图形化设置面板（`--settings`）、编辑、贴图或录屏均由托盘进程拉起独立的交互子进程（`--capture` / `--monitor` / `--settings` / `--edit` / `--pin` / `--ocr` / `--record`）；保存设置时通过 `WM_APP + 3` 消息通知托盘热重载 `settings.ini` 与全局快捷键；当最后一个交互窗口（`EditorWindow`、`PinWindow`、`OcrPopupWindow`、`CopyFeedbackWindow`、`SettingsWindow` 或录屏器）关闭时，子进程立即退出，彻底消除图形驱动与 COM 堆碎片残留。

### 3.2 短命隔离子进程三层 OCR（`--ocr-worker`）
- 无论是系统 `Windows.Media.Ocr`（加载后常驻 25–40 MB）还是离线 `onnxruntime.dll` + PP-OCRv4（推理峰值 120–180 MB），一旦进入主进程便难以完全卸载。
- `OcrEngine::RecognizeIsolated` 将输入 BGRA 位图与序列化 `OcrOptions` 写入 `Local\LiteOcrIn_<pid>_<seq>` 命名共享内存，无窗口拉起当前可执行文件的 `--ocr-worker` 模式执行推理，结果写回 `Local\LiteOcrOut_<pid>_<seq>` 后子进程立即终结。
- 实测在连续执行 Tier A、Tier B 与 Tier D 识别前后，宿主进程私有内存增量接近 **0.00 MB**。
- **三层自动回退引擎细节（`D → B → A`：优先高精度，逐级离线兜底）**：
  - **Tier A（`OcrEngine.cpp`）**：针对小尺寸截图自动 2× 双线性放大提升小字召回率，并通过 `CleanCjkSpaces` 消除中日韩字符与全角标点间的伪空格。
  - **Tier B（`OcrOnnx.cpp`）**：零 OpenCV 纯 C++20 实现——边缘像素复制填充（兼容深色界面截图）、ImageNet 均值方差归一化、高分屏 1280px 检测分辨率、DBNet 概率图 8-连通域 BFS 聚类、Vatti Unclip 轴对齐扩张、多列行重叠阅读序排序、高度 48px 等比缩放及 CTC Greedy 解码，并使用安全搜索路径加载 `onnxruntime.dll`。
  - **Tier D（`OcrVisionApi.cpp`）**：零第三方网络库，基于系统 `winhttp.dll` 组装内存 PNG Base64 Data URI 请求，内置 RFC 8259 递归下降 JSON 解析器（支持字符串与多段数组 `content`、4 MB 响应上限与 Header 清洗）读取 `/v1/chat/completions` 响应，原生支持 HTTPS 与本地 HTTP 推理服务端。

### 3.3 无驱动膨胀渲染策略（WARP 默认 + 硬件 GPU 可选）
- 在 Intel + NVIDIA 等双显卡平台上，创建硬件 `D3D_DRIVER_TYPE_HARDWARE` 设备会强制加载厂商着色器编译器与用户态驱动（常达 70–90 MB 私有内存）并可能唤醒独立显卡。
- `D2DContext` 默认采用 Windows 11 内置 AVX2 矢量化多线程 `D3D_DRIVER_TYPE_WARP` 设备驱动 Direct2D 1.3 特效链、原生 `ID2D1DeviceContext5::CreateSvgDocument` 与 `DXGI_SWAP_EFFECT_FLIP_DISCARD` 交换链，大幅压低活跃窗口内存；重度超大图用户可通过 `LITE_USE_HW_GPU=1` 随时切回硬件独显/核显加速。

### 3.4 非破坏性矢量栈与压缩字节预取
- `LiteSnip` 的 12 种标注工具（含实时聚光灯蒙版套索 `ID2D1Layer` + `D2D1_FILL_MODE_WINDING`）均以紧凑矢量参数存储，无限撤销/重做不产生全图位图拷贝，仅在复制/保存瞬间按原始像素分辨率离屏合成。
- `LitePhotos` 的 `FolderScanner` 异步线程仅预读相邻图片的原始磁盘压缩字节流；`FilmstripBar` 仅解码当前视口可见缩略图并在上传 `ID2D1Bitmap1` 后释放 CPU 像素缓冲。

---

## 4. 目录结构

```text
LiteWinTools/
├── build.ps1                         # 增量并行 C++20 构建脚本（自动探测 VS/MSVC 或自定义工具链）
├── Makefile                          # nmake 快捷入口封装
├── LICENSE                           # MIT 开源许可证
├── THIRD_PARTY_NOTICES.md            # 可选离线 OCR 组件第三方许可声明
├── docs/
│   └── ARCHITECTURE.md               # 架构设计与内存治理文档
├── src/
│   ├── core/                         # LiteCore.lib 共享底层模块（图形、编解码、三层 OCR、配置、主题）
│   ├── snip/                         # LiteSnip.exe（托盘热键守护、选区/聚光套索浮层、矢量标注、贴图、OCR 浮窗、MP4 录屏）
│   └── photos/                       # LitePhotos.exe（主看图器、GPU 调色滤镜管线、胶片缩略图条、EXIF/直方图面板、目录预取）
├── third_party/
│   └── onnxruntime/                  # ONNX Runtime C API 头文件（MIT）
├── tools/
│   ├── gen_res.ps1                   # 零 rc.exe 依赖的原生 .res 生成器（多尺寸矢量图标 + VS_VERSION_INFO + PerMonitorV2 清单）
│   └── download_ocr_models.ps1       # 一键下载并做全量 SHA-256 校验的 Tier B 模型与运行时拉取脚本
└── tests/
    └── verify_suite.ps1              # 端到端自动化验证与内存预算回归测试套件
```
