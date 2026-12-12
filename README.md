# LiteWinTools

面向 Windows 11 / 10 x64 的纯原生 **C++20** 极致轻量截图与看图工具套件，用于替代日常后台常驻内存偏高的系统 UWP `SnippingTool.exe` 与 `Microsoft.Photos.exe`。

无第三方 GUI 框架依赖，静态链接运行库（`/MT`），绿色单文件即点即用；默认不修改、不卸载系统原有组件。

| v0.2.0 下载 | 体积 | 说明 |
| --- | ---: | --- |
| [**LiteSnip.exe**（单文件截图）](https://github.com/AliceJump/LiteWinTools/releases/download/v0.2.0/LiteSnip.exe) | 828 KiB | 单个 EXE 即可运行。含全局截图热键接管（退出自动还原系统原设置）、选区/套索/全屏统一即拷即退、原生中文 IME 内联文字标注、全操作撤销栈、屏幕置顶贴图、H.264 MP4 录屏，以及异步可取消的视觉 API（Tier D）+ 系统原生快识（Tier A）隔离 OCR。 |
| [**LitePhotos.exe**（单文件看图）](https://github.com/AliceJump/LiteWinTools/releases/download/v0.2.0/LitePhotos.exe) | 736 KiB | 单个 EXE 即可运行。支持 15+ 种主流与专业图片格式（含 PBM/16-bit PNM）、Direct2D 原生 SVG 矢量渲染与缩略图、GIF 逐帧控制、GPU 实时调色与滤镜裁剪、任意双图同步对比（含 SVG）、原子安全保存、EXIF 直方图与异步隔离 OCR。 |
| [**Lite 轻量合集 ZIP**](https://github.com/AliceJump/LiteWinTools/releases/download/v0.2.0/LiteWinTools-v0.2.0-lite-windows-x64.zip) | ~771 KiB | 包含 `LiteSnip.exe` + `LitePhotos.exe` 双单文件，零外部 DLL 依赖，解压即用。 |
| [**Full 离线完整版 ZIP**](https://github.com/AliceJump/LiteWinTools/releases/download/v0.2.0/LiteWinTools-v0.2.0-full-windows-x64.zip) | ~18.7 MiB | 在双主程序基础上预置 `models/ocr/`（`onnxruntime.dll` + PP-OCRv4 Mobile 检测/识别模型与词典，全量 SHA-256 校验），解压到可写目录即可离线使用 **D → B → A 全三层自动回退 OCR**。 |

[发布记录](https://github.com/AliceJump/LiteWinTools/releases) · [架构设计文档](docs/ARCHITECTURE.md) · [第三方开源声明](THIRD_PARTY_NOTICES.md)

---

## 实测资源占用对比

测试环境：Windows 11 23H2 x64（1080p @ 144Hz，125% DPI，集显 + 独显双显卡环境）：

| 工具 / 运行状态 | 二进制体积 | 冷启动耗时 | 工作集 (Working Set) | 私有内存 (Private) | 生命周期行为 |
| --- | ---: | ---: | ---: | ---: | --- |
| 系统 `SnippingTool.exe`（后台挂起） | — | — | ~10.5 MB | **~74.7 MB** | 关闭窗口后仍驻留后台 |
| **`LiteSnip.exe --tray`（托盘守护）** | **828 KiB** | — | **~0.24 MB** | **~1.4–1.7 MB** | **零图形 / OCR / 网络 / COM DLL 加载**，常驻降低约 98% |
| **`LiteSnip.exe --edit`（标注编辑器）** | 828 KiB | **~56–80 ms** | ~47.9 MB | **~21.0 MB** | 关闭窗口进程即退，内存归 **0 MB** |
| 系统 `Microsoft.Photos.exe`（后台挂起） | — | — | ~2.8 MB | **~117.5 MB** | UWP 挂起缓存常驻超百兆 |
| **`LitePhotos.exe`（空看图窗口）** | **736 KiB** | **~51–90 ms** | ~28.5 MB | **~9.7 MB** | 无后台常驻，关闭窗口即归 **0 MB** |
| **三层异步隔离 OCR 子进程（A / B / D）** | — | — | — | **+0.00 MB 残留** | 后台异步调度短命 `--ocr-worker`，不阻塞 UI，识别完立即退出释放 |

---

## 核心轻量化架构

1. **单二进制多角色 + `/DELAYLOAD` 物理隔离（`LiteSnip.exe`）**
   - 托盘常驻模式（`--tray`）仅运行极简 Win32 消息窗口、热键钩子与通知栏图标；`d3d11.dll`、`d2d1.dll`、`dxgi.dll`、`dwrite.dll`、`mfplat.dll`、`winhttp.dll` 及 WinRT 组件全部通过 `/DELAYLOAD` 隔离，常驻态从不触发加载。
   - 按下热键或点击托盘时毫秒级拉起交互子进程；截图、贴图、编辑或录屏全部关闭后交互进程直接退出，由操作系统 100% 回收图形堆与纹理内存。
2. **短命子进程隔离的三层自动回退 OCR（`--ocr-worker`）**
   - 无论是 `LiteSnip`还是 `LitePhotos`，每次触发文字识别均通过命名共享内存（`CreateFileMappingW`）将像素传给无窗口 `--ocr-worker` 子进程，识别结束立即销毁子进程，宿主进程不残留任何 WinRT OCR 或 ONNX Runtime 模型内存。
   - 支持 **Auto（`D → B → A` 优先高精度自动回退）** 与手动单层切换：
     - **Tier D（可插拔视觉大模型 API，最高精度）**：基于原生 `winhttp.dll` 兼容任意 OpenAI `/v1/chat/completions` 多模态接口（支持云端 GPT-4o / Claude / Qwen-VL / Gemini 兼容端点，或本地 Ollama / LM Studio / vLLM）。
     - **Tier B（离线高精度 PP-OCRv4）**：纯 C++20 自研前/后处理管线（DBNet 8-连通域提取、Vatti Unclip 文本框扩张、行阅读序重排与 CTC 贪心解码，零 OpenCV 依赖），动态加载 `models/ocr/onnxruntime.dll` 与 PP-OCRv4 Mobile 模型，擅长代码符号、小字号与复杂背景。
     - **Tier A（系统原生快识，离线兜底）**：调用系统自带 `Windows.Media.Ocr` 并内置中英文排版清洗（自动消除汉字与全角标点间的多余空格，保留英文单词间距），0 额外体积、百毫秒级响应。
3. **无显卡驱动膨胀渲染管线 + 压缩字节预加载**
   - 双显卡设备在创建硬件 D3D11 设备时，厂商驱动（如 Intel `igc64.dll` 或 NVIDIA `nvwgf2umx.dll`）往往强制映射 70–90 MB 私有内存并可能唤醒独显。`D2DContext` 默认采用 Windows 原生 AVX2 多线程 D3D11 WARP 引擎驱动全套 Direct2D 1.3 特效、原生 SVG 与 DXGI Flip-Model SwapChain；如需强制启用硬件 GPU，设置环境变量 `LITE_USE_HW_GPU=1` 即可切换。
   - `LitePhotos` 后台仅异步预取相邻图片的**磁盘压缩字节**而非解压后的巨幅 RGBA 位图，底部胶片缩略图条按视口虚拟化解码并受严格 LRU 容量约束。

---

## `LiteSnip.exe` 使用指南

### 快速上手
1. 双击 `LiteSnip.exe`（默认等效 `--tray`），程序静默驻留在系统托盘（再次双击已运行的 `LiteSnip.exe` 会直接唤起一次区域截图）。
2. 默认自动接管系统截图热键（首次接管前自动记录系统 `PrintScreenKeyForSnippingEnabled` 原始状态，在托盘右键菜单关闭「接管系统截图键」或退出 `LiteSnip` 时自动还原系统原设置；全局热键冲突时通过托盘气泡明确提醒；若需在管理员权限窗口内拦截全局热键，请以管理员身份运行 `LiteSnip.exe`）：
   - **`Win + Shift + S`** / **`PrintScreen`** / **`Alt + A`**：区域 / 智能窗口探测截图
   - **`Win + Shift + T`** / **`Alt + O`**：框选即提字（弹出可一键切换 D/B/A 引擎、支持后台异步取消的悬浮 OCR 编辑器并自动复制）
   - **`Alt + PrintScreen`**：智能窗口截图（基于 `DWMWA_EXTENDED_FRAME_BOUNDS` 精准剔除 Win11 隐形阴影边）
   - **`Ctrl + PrintScreen`** / **`Alt + S`**：全屏截图（与区域/套索一致：开启默认即拷时直接写入剪贴板并退出，免进编辑器）
   - **`Alt + D`**：延时 3 秒截图（带置顶可 `Esc` 取消的倒计时浮窗）
   - **`Alt + R`**：区域录屏（带免入镜录屏红框，原生 Media Foundation H.264 MP4 硬/软编码自动回退，真实 QPC 时间轴，零 FFmpeg 依赖）
3. **捕获即复制与临时标注切换（全模式行为一致）**：
   - 默认开启「捕获后立即复制到剪贴板」：无论是**矩形选区、单击窗口、自由套索还是全屏截图**，完成后均立即复制到剪贴板并退出（免点确认对号、不强跳编辑器）。
   - 需要停留在工具栏画箭头、打码、贴图或二次精调选区时：**按住 `Ctrl` 再松开鼠标（或按住 `Ctrl` 点击顶栏全屏）**即可停留在选区标注工具栏，也可在截图顶栏或托盘菜单切换该默认行为。

### 截图选区与标注编辑器快捷键

| 快捷键 / 操作 | 功能说明 |
| --- | --- |
| 自由套索模式 | 拖动过程中实时透亮显示套索多边形内部并暗化外部区域，支持双层防撞色细描边与虚线闭合引导，导出保留精准透明 Alpha 通道。 |
| `C` / `Shift + C` | 复制当前像素级放大镜（11×11）中心点的 `HEX` / `RGB` 色值。 |
| `方向键` / `Shift + 方向键` | 1px 精细平移选区 / 1px 微调选区宽高；拖拽时按住 `Shift` 锁定正方形。 |
| `T`（选区） / `P`（编辑器） | **屏幕置顶贴图（Pin to Screen）**：支持拖拽、滚轮缩放、`Ctrl + 滚轮` 调透明度、双击最小化为紧凑胶囊、右键转入编辑器。 |
| `O` | 触发隔离子进程 OCR，支持词框高亮、点选复制、点击词框直接涂黑脱敏，以及一键切换 `D视觉 / B离线 / A快识`。 |
| `1`–`9` / `T` / `N` / `V` | 切换矩形、椭圆、箭头、直线、平滑画笔、荧光笔、像素马赛克、局部裁剪 GPU 高斯模糊、涂黑脱敏、**原生中文 IME 内联多行文字**、自动步骤序号 `①②③`、对象选择拖拽工具。 |
| `Ctrl + Z` / `Ctrl + Y` | 全操作撤销 / 重做（覆盖新增标注、拖拽移动、删除标注，以及编辑器内的裁剪、旋转与翻转）；选中已有标注后可拖拽移动或按 `Delete` 删除。 |
| `Ctrl + C` / `Ctrl + S` / `Ctrl + Shift + S` | 双格式兼容写入剪贴板（PNG + `CF_DIBV5`） / 另存为 / 毫秒级防重名原子快存（可选圆角渐变阴影美化导出）。 |

### 命令行参数
```powershell
LiteSnip.exe [--tray]              # 启动极简托盘守护（默认）
LiteSnip.exe --capture             # 单次区域 / 窗口截图（完成后立即退出）
LiteSnip.exe --window              # 智能窗口截图
LiteSnip.exe --lasso               # 自由套索截图
LiteSnip.exe --ocr                 # 框选 OCR 提字
LiteSnip.exe --fullscreen          # 全屏截图（遵循立即复制设置：开启时即拷即退，关闭时进入选区工具栏）
LiteSnip.exe --delay 3             # 延时 N 秒后截图
LiteSnip.exe --record              # 区域 H.264 MP4 录屏
LiteSnip.exe --edit [图片路径]     # 打开独立标注编辑器
LiteSnip.exe --edit-clipboard      # 直接编辑剪贴板中的图像
LiteSnip.exe --version | --help    # 查看版本或命令行帮助
```

---

## `LitePhotos.exe` 使用指南

### 支持格式
- **系统 WIC 原生硬解（含 EXIF 方向自动校正与嵌入 ICC 色彩转换）**：`PNG`、`JPG/JPEG`、`BMP`、`GIF`（多帧动图）、`WebP`、`TIFF`（多页）、`ICO`、`DDS`，以及安装了系统扩展时的 `HEIC/HEIF`、`AVIF`、`JXL` 与相机 `RAW`（`CR2/CR3/NEF/ARW/DNG` 等）。
- **内置零依赖引擎**：Direct2D 硬件矢量无损缩放渲染 `SVG`；原生内置 `TGA`、`PPM/PGM/PBM` 解码器。

### 常用与高阶快捷键

| 快捷键 / 操作 | 功能说明 |
| --- | --- |
| `←` / `→` / `PageUp` / `PageDown` / `Home` / `End` | 同目录图片高速切换（Windows 自然文件名排序，后台压缩字节预取）。 |
| 滚轮 / `+` / `-` / `0` / `1` / 双击 | 以鼠标光标为中心平滑缩放（放大 ≥ 600% 自动叠加像素网格）；`0` 适应窗口，`1` 100% 原始像素。 |
| `Q` / `E` / `H` / `V` | 左旋 90° / 右旋 90° / 水平翻转 / 垂直翻转。 |
| `Ctrl + E` | 展开右侧 **GPU 实时调色与裁剪抽屉**（支持小窗口滚轮滚动与双击滑块归零）：支持亮度、对比度、曝光、饱和度、色温、色调（Tint）、高光阴影、锐化、暗角、7 款一键滤镜、多比例裁剪（自由 / 1:1 / 16:9 / 4:3 / 3:2）与角度拉直；按住 `\` 键实时对比原图，切图或关闭时自动保护未保存修改。 |
| `C` | **双图并排同步对比模式**：支持右键菜单或按钮右键自选任意第二张图片（支持位图与 SVG 矢量图），以悬停半屏为中心同步联动缩放与平移。 |
| `O` | 隔离子进程 OCR 提字（右键菜单可切换默认 D / B / A 引擎）。 |
| `I` / `F` / `B` | 开关右侧 EXIF 元数据与实时 RGB/亮度直方图面板 / 开关底部虚拟化胶片缩略图条 / 切换透明背景（棋盘格、深色、浅色）。 |
| `Space` / `,` / `.` | GIF 动图播放/暂停、上一帧/下一帧逐帧步进（支持倍速切换与单帧导出 PNG）。 |
| `F5` / `F11` / `Ctrl + V` / `Delete` | 幻灯片自动放映 / 沉浸式无边框全屏 / 直接粘贴查看剪贴板图片 / 安全移入系统回收站。 |

---

## 配置文件与三层 OCR 设置

所有用户设置保存在 `%LOCALAPPDATA%\LiteWinTools\settings.ini`（也可在托盘菜单或 OCR 浮窗点击「配置 API」直接打开）。如需启用 **Tier D（视觉大模型 API）**，在 `[Ocr]` 段填入任意兼容 OpenAI Chat Completions 的多模态接口即可：

```ini
[Ocr]
; 0 = Auto (D->B->A 优先高精度自动回退), 1 = Tier A 系统快识, 2 = Tier B 离线 PP-OCRv4, 3 = Tier D 视觉 API
DefaultTier=0
Lang=zh-Hans-CN
CleanCjkSpaces=1
; 留空时默认读取 <程序目录>\models\ocr
ModelDir=
; 示例 1：云端 OpenAI 兼容多模态接口（ApiKey 也可留空并通过环境变量 LITE_OCR_API_KEY 注入）
ApiUrl=https://api.openai.com/v1/chat/completions
ApiKey=sk-your-api-key
ApiModel=gpt-4o-mini
; 示例 2：本地 Ollama / LM Studio (无需外网，ApiKey 可留空)
; ApiUrl=http://127.0.0.1:11434/v1/chat/completions
; ApiModel=qwen2.5vl:7b
ApiTimeoutMs=30000
```

---

## 从源码构建与自动化验证

### 环境要求
- Windows 10 / 11 x64
- Visual Studio 2022（含「使用 C++ 的桌面开发」工作负载）或独立 MSVC v143+ Build Tools + Windows 10/11 SDK（含 C++/WinRT 头文件）
- PowerShell 5.1+ 或 PowerShell 7+（构建脚本内置零 `rc.exe` 依赖的原生 `.res` 矢量图标与 Per-Monitor V2 DPI Manifest 生成器）

### 构建步骤
```powershell
# 1. 编译 LiteCore.lib + LiteSnip.exe + LitePhotos.exe (Release x64)
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Target All -Config Release

# 2.（可选）下载并校验 Tier B 离线推理所需的 ONNX Runtime 1.20.1 与 PP-OCRv4 Mobile 模型至 build\bin\models\ocr
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\download_ocr_models.ps1

# 3. 运行全链路自动化功能与内存基准验证套件（常驻内存/DLL 隔离断言、A/B/D 三层 OCR、7 格式编解码、MP4 录屏与真实 GUI 退出归零）
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\verify_suite.ps1
```

若使用自定义便携版 MSVC 工具链，可通过 `-VcVars <path-to-vcvars.cmd>` 参数、环境变量 `LITEWINTOOLS_VCVARS` 或仓库根目录下的本地 `build.local.ps1`（已被 `.gitignore` 忽略）指定初始化脚本。

---

## 开源许可

本项目源码采用 [MIT License](LICENSE) 开源。完整版发行包中可选附带的 ONNX Runtime 与 PP-OCRv4 离线模型遵循各自的 MIT / Apache-2.0 许可，详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
