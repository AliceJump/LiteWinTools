#include "core/OcrOnnx.h"

#define ORT_API_MANUAL_INIT
#include <onnxruntime_c_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <queue>
#include <thread>

namespace lite {

namespace {

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring FindOrtDllPath(const std::wstring& modelDir) {
    std::wstring p1 = modelDir + L"\\onnxruntime.dll";
    if (FileExists(p1)) return p1;
    std::wstring p2 = GetExeDir() + L"\\onnxruntime.dll";
    if (FileExists(p2)) return p2;
    wchar_t sysDir[MAX_PATH]{};
    if (GetSystemDirectoryW(sysDir, MAX_PATH) > 0) {
        std::wstring p3 = std::wstring(sysDir) + L"\\onnxruntime.dll";
        if (FileExists(p3)) return p3;
    }
    return {};
}

struct OrtRuntime {
    HMODULE dll = nullptr;
    const OrtApi* api = nullptr;
    uint32_t apiVer = 0;

    ~OrtRuntime() {
        if (dll) FreeLibrary(dll);
    }

    bool Load(const std::wstring& dllPath, std::wstring& err) {
        dll = LoadLibraryExW(dllPath.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!dll) {
            dll = LoadLibraryW(dllPath.c_str());
        }
        if (!dll) {
            err = L"无法加载 onnxruntime.dll (" + dllPath + L")";
            return false;
        }
        using GetApiBaseFn = const OrtApiBase* (ORT_API_CALL*)(void);
        auto fn = reinterpret_cast<GetApiBaseFn>(GetProcAddress(dll, "OrtGetApiBase"));
        if (!fn) {
            err = L"onnxruntime.dll 缺少 OrtGetApiBase 导出";
            return false;
        }
        const OrtApiBase* base = fn();
        if (!base) {
            err = L"OrtGetApiBase 返回空";
            return false;
        }
        const uint32_t candidates[] = { ORT_API_VERSION, 17, 14, 12 };
        for (uint32_t v : candidates) {
            const OrtApi* a = base->GetApi(v);
            if (a) {
                api = a;
                apiVer = v;
                return true;
            }
        }
        err = L"onnxruntime.dll API 版本过低，请使用 1.12+ (已附带 1.20.1)";
        return false;
    }

    bool Check(OrtStatus* st, std::wstring& err) const {
        if (!st) return true;
        const char* msg = api->GetErrorMessage(st);
        err = Utf8ToWide(msg ? msg : "ORT unknown error");
        api->ReleaseStatus(st);
        return false;
    }
};

struct TextBox {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    std::wstring text;
};

// Converts PixelBuffer (straight or premultiplied BGRA) into opaque straight BGR bytes
void ConvertToOpaqueBgr(const PixelBuffer& img, std::vector<uint8_t>& outBgr) {
    outBgr.resize(static_cast<size_t>(img.width) * img.height * 3);
    for (int y = 0; y < img.height; ++y) {
        const uint8_t* src = img.Row(y);
        uint8_t* dst = outBgr.data() + static_cast<size_t>(y) * img.width * 3;
        for (int x = 0; x < img.width; ++x, src += 4, dst += 3) {
            uint32_t a = src[3];
            if (a == 255) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
            } else if (a == 0) {
                dst[0] = dst[1] = dst[2] = 255;
            } else if (img.premultiplied) {
                uint32_t inv = 255 - a;
                dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255, src[0] + inv));
                dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255, src[1] + inv));
                dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255, src[2] + inv));
            } else {
                uint32_t inv = 255 - a;
                dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255, (src[0] * a + 255 * inv + 127) / 255));
                dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255, (src[1] * a + 255 * inv + 127) / 255));
                dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255, (src[2] * a + 255 * inv + 127) / 255));
            }
        }
    }
}

void BilinearResizeBgr(const uint8_t* src, int sw, int sh, int srcStrideBytes,
                       int dstW, int dstH, std::vector<uint8_t>& outBgr) {
    outBgr.resize(static_cast<size_t>(dstW) * dstH * 3);
    float scaleX = static_cast<float>(sw) / static_cast<float>(std::max(1, dstW));
    float scaleY = static_cast<float>(sh) / static_cast<float>(std::max(1, dstH));

    for (int dy = 0; dy < dstH; ++dy) {
        float fy = (dy + 0.5f) * scaleY - 0.5f;
        int y0 = Clamp(static_cast<int>(std::floor(fy)), 0, sh - 1);
        int y1 = std::min(y0 + 1, sh - 1);
        float wy = Clamp(fy - y0, 0.0f, 1.0f);
        const uint8_t* row0 = src + static_cast<size_t>(y0) * srcStrideBytes;
        const uint8_t* row1 = src + static_cast<size_t>(y1) * srcStrideBytes;
        uint8_t* dst = outBgr.data() + static_cast<size_t>(dy) * dstW * 3;

        for (int dx = 0; dx < dstW; ++dx, dst += 3) {
            float fx = (dx + 0.5f) * scaleX - 0.5f;
            int x0 = Clamp(static_cast<int>(std::floor(fx)), 0, sw - 1);
            int x1 = std::min(x0 + 1, sw - 1);
            float wx = Clamp(fx - x0, 0.0f, 1.0f);

            float w00 = (1.0f - wx) * (1.0f - wy);
            float w10 = wx * (1.0f - wy);
            float w01 = (1.0f - wx) * wy;
            float w11 = wx * wy;

            const uint8_t* p00 = row0 + x0 * 3;
            const uint8_t* p10 = row0 + x1 * 3;
            const uint8_t* p01 = row1 + x0 * 3;
            const uint8_t* p11 = row1 + x1 * 3;

            for (int c = 0; c < 3; ++c) {
                float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                dst[c] = static_cast<uint8_t>(Clamp(static_cast<int>(std::lround(v)), 0, 255));
            }
        }
    }
}

bool LoadDictionary(const std::wstring& path, std::vector<std::wstring>& dict) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (content.size() >= 3 &&
        static_cast<uint8_t>(content[0]) == 0xEF &&
        static_cast<uint8_t>(content[1]) == 0xBB &&
        static_cast<uint8_t>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    dict.clear();
    dict.push_back(L""); // index 0 = CTC blank
    size_t start = 0;
    while (start < content.size()) {
        size_t end = content.find('\n', start);
        if (end == std::string::npos) end = content.size();
        size_t len = end - start;
        while (len > 0 && (content[start + len - 1] == '\r' || content[start + len - 1] == '\n')) {
            --len;
        }
        if (len > 0) {
            dict.push_back(Utf8ToWide(std::string_view(content.data() + start, len)));
        }
        start = end + 1;
    }
    if (dict.empty() || dict.back() != L" ") {
        dict.push_back(L" "); // space character at end (PaddleOCR use_space_char=true)
    }
    return dict.size() > 10;
}

std::vector<TextBox> ExtractDetBoxes(const float* probMap, int mw, int mh,
                                     int pad, int pw, int ph, int origW, int origH) {
    constexpr float kBinThresh = 0.30f;
    constexpr float kBoxThresh = 0.55f;
    constexpr float kUnclipRatio = 1.6f;

    std::vector<uint8_t> visited(static_cast<size_t>(mw) * mh, 0);
    std::vector<TextBox> boxes;
    std::queue<int> q;

    static constexpr int dx8[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
    static constexpr int dy8[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

    for (int y = 0; y < mh; ++y) {
        for (int x = 0; x < mw; ++x) {
            size_t idx = static_cast<size_t>(y) * mw + x;
            if (visited[idx] || probMap[idx] <= kBinThresh) continue;

            visited[idx] = 1;
            q.push(static_cast<int>(idx));

            int minX = x, maxX = x, minY = y, maxY = y;
            int area = 0;
            double probSum = 0.0;

            while (!q.empty()) {
                int cur = q.front();
                q.pop();
                int cy = cur / mw;
                int cx = cur % mw;
                ++area;
                probSum += probMap[cur];
                minX = std::min(minX, cx);
                maxX = std::max(maxX, cx);
                minY = std::min(minY, cy);
                maxY = std::max(maxY, cy);

                for (int k = 0; k < 8; ++k) {
                    int nx = cx + dx8[k];
                    int ny = cy + dy8[k];
                    if (nx < 0 || nx >= mw || ny < 0 || ny >= mh) continue;
                    size_t nidx = static_cast<size_t>(ny) * mw + nx;
                    if (!visited[nidx] && probMap[nidx] > kBinThresh) {
                        visited[nidx] = 1;
                        q.push(static_cast<int>(nidx));
                    }
                }
            }

            float bw = static_cast<float>(maxX - minX + 1);
            float bh = static_cast<float>(maxY - minY + 1);
            float meanProb = static_cast<float>(probSum / std::max(1, area));
            if (area < 6 || bw < 3.0f || bh < 3.0f || meanProb < kBoxThresh) continue;

            // DBNet Vatti unclip expansion for axis-aligned rectangle
            float dist = (bw * bh * kUnclipRatio) / (2.0f * (bw + bh));
            float ex = std::min(dist * 1.15f, bw * 0.5f + 12.0f);
            float ey = std::min(dist, bh * 1.25f);

            float sx = static_cast<float>(pw) / static_cast<float>(mw);
            float sy = static_cast<float>(ph) / static_cast<float>(mh);

            int ox0 = Clamp(static_cast<int>(std::floor((minX - ex) * sx)) - pad, 0, origW);
            int oy0 = Clamp(static_cast<int>(std::floor((minY - ey) * sy)) - pad, 0, origH);
            int ox1 = Clamp(static_cast<int>(std::ceil((maxX + 1 + ex) * sx)) - pad, 0, origW);
            int oy1 = Clamp(static_cast<int>(std::ceil((maxY + 1 + ey) * sy)) - pad, 0, origH);

            if (ox1 - ox0 >= 4 && oy1 - oy0 >= 4) {
                boxes.push_back({ ox0, oy0, ox1, oy1, {} });
            }
        }
    }

    // Only fall back to whole-image recognition for compact single-line crops (avoid hallucinating text on blank photos)
    if (boxes.empty() && origH <= 180) {
        boxes.push_back({ 0, 0, origW, origH, {} });
    }

    // Sort in reading order: top-to-bottom, grouping overlapping rows left-to-right
    std::sort(boxes.begin(), boxes.end(), [](const TextBox& a, const TextBox& b) {
        return a.y0 < b.y0;
    });

    std::vector<TextBox> ordered;
    ordered.reserve(boxes.size());
    size_t i = 0;
    while (i < boxes.size()) {
        size_t j = i + 1;
        int rowTop = boxes[i].y0;
        int rowBottom = boxes[i].y1;
        while (j < boxes.size()) {
            int overlap = std::min(rowBottom, boxes[j].y1) - std::max(rowTop, boxes[j].y0);
            int minH = std::min(rowBottom - rowTop, boxes[j].y1 - boxes[j].y0);
            if (overlap > 0 && overlap >= static_cast<int>(0.45f * std::max(1, minH))) {
                rowTop = std::min(rowTop, boxes[j].y0);
                rowBottom = std::max(rowBottom, boxes[j].y1);
                ++j;
            } else {
                break;
            }
        }
        std::sort(boxes.begin() + i, boxes.begin() + j, [](const TextBox& a, const TextBox& b) {
            return a.x0 < b.x0;
        });
        for (size_t k = i; k < j; ++k) ordered.push_back(std::move(boxes[k]));
        i = j;
    }

    return ordered;
}

bool GetSessionIONames(const OrtRuntime& ort, OrtSession* sess, OrtAllocator* alloc,
                       std::string& inName, std::string& outName, std::wstring& err) {
    char* inPtr = nullptr;
    char* outPtr = nullptr;
    if (!ort.Check(ort.api->SessionGetInputName(sess, 0, alloc, &inPtr), err)) return false;
    if (!ort.Check(ort.api->SessionGetOutputName(sess, 0, alloc, &outPtr), err)) {
        if (inPtr) ort.Check(ort.api->AllocatorFree(alloc, inPtr), err);
        return false;
    }
    inName = inPtr ? inPtr : "x";
    outName = outPtr ? outPtr : "output";
    if (inPtr) ort.api->AllocatorFree(alloc, inPtr);
    if (outPtr) ort.api->AllocatorFree(alloc, outPtr);
    return true;
}

} // namespace

std::wstring OcrOnnx::ResolveModelDir(const std::wstring& configuredDir) {
    if (!configuredDir.empty()) return configuredDir;
    return GetExeDir() + L"\\models\\ocr";
}

bool OcrOnnx::IsAvailable(const std::wstring& configuredDir) {
    std::wstring dir = ResolveModelDir(configuredDir);
    if (!FileExists(dir + L"\\ch_PP-OCRv4_det_mobile.onnx")) return false;
    if (!FileExists(dir + L"\\ch_PP-OCRv4_rec_mobile.onnx")) return false;
    if (!FileExists(dir + L"\\ppocr_keys_v1.txt")) return false;
    return !FindOrtDllPath(dir).empty();
}

OcrResult OcrOnnx::Recognize(const PixelBuffer& img, const std::wstring& configuredDir) {
    OcrResult res{};
    res.tierUsed = OcrTier::TierB_OnnxPPOCR;
    res.engineName = L"B·PP-OCRv4离线";

    if (!img.Valid()) {
        res.errorMessage = L"无效的图像数据";
        return res;
    }

    std::wstring modelDir = ResolveModelDir(configuredDir);
    std::wstring detPath = modelDir + L"\\ch_PP-OCRv4_det_mobile.onnx";
    std::wstring recPath = modelDir + L"\\ch_PP-OCRv4_rec_mobile.onnx";
    std::wstring dictPath = modelDir + L"\\ppocr_keys_v1.txt";

    if (!FileExists(detPath) || !FileExists(recPath) || !FileExists(dictPath)) {
        res.errorMessage = L"未找到 PP-OCRv4 离线模型（需置于 " + modelDir + L"），请下载 Full 完整版 ZIP 或运行 tools\\download_ocr_models.ps1";
        return res;
    }

    std::wstring dllPath = FindOrtDllPath(modelDir);
    if (dllPath.empty()) {
        res.errorMessage = L"未找到 onnxruntime.dll，请下载 Full 完整版 ZIP 或运行 tools\\download_ocr_models.ps1";
        return res;
    }

    std::vector<std::wstring> dict;
    if (!LoadDictionary(dictPath, dict)) {
        res.errorMessage = L"无法加载 PP-OCR 词典: " + dictPath;
        return res;
    }

    OrtRuntime ort;
    if (!ort.Load(dllPath, res.errorMessage)) return res;

    OrtEnv* env = nullptr;
    OrtSessionOptions* sessOpts = nullptr;
    OrtSession* detSess = nullptr;
    OrtSession* recSess = nullptr;
    OrtMemoryInfo* memInfo = nullptr;
    OrtAllocator* alloc = nullptr;

    auto cleanup = [&]() {
        if (recSess) ort.api->ReleaseSession(recSess);
        if (detSess) ort.api->ReleaseSession(detSess);
        if (memInfo) ort.api->ReleaseMemoryInfo(memInfo);
        if (sessOpts) ort.api->ReleaseSessionOptions(sessOpts);
        if (env) ort.api->ReleaseEnv(env);
    };

    if (!ort.Check(ort.api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "LiteOcr", &env), res.errorMessage)) {
        cleanup();
        return res;
    }
    if (!ort.Check(ort.api->CreateSessionOptions(&sessOpts), res.errorMessage)) {
        cleanup();
        return res;
    }
    unsigned int hw = std::thread::hardware_concurrency();
    int intraThreads = Clamp(static_cast<int>(hw / 2), 1, 4);
    ort.Check(ort.api->SetIntraOpNumThreads(sessOpts, intraThreads), res.errorMessage);
    ort.Check(ort.api->SetInterOpNumThreads(sessOpts, 1), res.errorMessage);
    ort.Check(ort.api->SetSessionGraphOptimizationLevel(sessOpts, ORT_ENABLE_EXTENDED), res.errorMessage);

    if (!ort.Check(ort.api->CreateSession(env, detPath.c_str(), sessOpts, &detSess), res.errorMessage) ||
        !ort.Check(ort.api->CreateSession(env, recPath.c_str(), sessOpts, &recSess), res.errorMessage) ||
        !ort.Check(ort.api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memInfo), res.errorMessage) ||
        !ort.Check(ort.api->GetAllocatorWithDefaultOptions(&alloc), res.errorMessage)) {
        cleanup();
        return res;
    }

    std::string detInName, detOutName, recInName, recOutName;
    if (!GetSessionIONames(ort, detSess, alloc, detInName, detOutName, res.errorMessage) ||
        !GetSessionIONames(ort, recSess, alloc, recInName, recOutName, res.errorMessage)) {
        cleanup();
        return res;
    }

    // 1. Prepare opaque straight BGR image with edge-replicated 16px border (works cleanly on dark-mode screenshots too!)
    std::vector<uint8_t> origBgr;
    ConvertToOpaqueBgr(img, origBgr);

    constexpr int kPad = 16;
    int pw = img.width + kPad * 2;
    int ph = img.height + kPad * 2;
    std::vector<uint8_t> padBgr(static_cast<size_t>(pw) * ph * 3);
    for (int y = 0; y < ph; ++y) {
        int sy = Clamp(y - kPad, 0, img.height - 1);
        const uint8_t* srcRow = origBgr.data() + static_cast<size_t>(sy) * img.width * 3;
        uint8_t* dstRow = padBgr.data() + static_cast<size_t>(y) * pw * 3;
        for (int x = 0; x < kPad; ++x) {
            dstRow[x * 3 + 0] = srcRow[0];
            dstRow[x * 3 + 1] = srcRow[1];
            dstRow[x * 3 + 2] = srcRow[2];
        }
        std::memcpy(dstRow + static_cast<size_t>(kPad) * 3, srcRow, static_cast<size_t>(img.width) * 3);
        const uint8_t* rightPx = srcRow + static_cast<size_t>(img.width - 1) * 3;
        for (int x = 0; x < kPad; ++x) {
            uint8_t* d = dstRow + static_cast<size_t>(kPad + img.width + x) * 3;
            d[0] = rightPx[0];
            d[1] = rightPx[1];
            d[2] = rightPx[2];
        }
    }

    // 2. DET stage (allow up to 1280px longest side for sharp 1080p/4K UI text detection)
    int maxSide = std::max(pw, ph);
    float detScale = (maxSide > 1280) ? (1280.0f / static_cast<float>(maxSide)) : 1.0f;
    int resizeW = std::max(32, static_cast<int>(std::lround((pw * detScale) / 32.0f)) * 32);
    int resizeH = std::max(32, static_cast<int>(std::lround((ph * detScale) / 32.0f)) * 32);

    std::vector<uint8_t> detBgr;
    BilinearResizeBgr(padBgr.data(), pw, ph, pw * 3, resizeW, resizeH, detBgr);

    std::vector<float> detInput(static_cast<size_t>(3) * resizeH * resizeW);
    static constexpr float kDetMean[3] = { 0.485f, 0.456f, 0.406f };
    static constexpr float kDetStd[3]  = { 0.229f, 0.224f, 0.225f };
    size_t detPlane = static_cast<size_t>(resizeH) * resizeW;
    for (size_t i = 0; i < detPlane; ++i) {
        detInput[0 * detPlane + i] = (detBgr[i * 3 + 0] / 255.0f - kDetMean[0]) / kDetStd[0];
        detInput[1 * detPlane + i] = (detBgr[i * 3 + 1] / 255.0f - kDetMean[1]) / kDetStd[1];
        detInput[2 * detPlane + i] = (detBgr[i * 3 + 2] / 255.0f - kDetMean[2]) / kDetStd[2];
    }

    int64_t detShape[4] = { 1, 3, resizeH, resizeW };
    OrtValue* detInVal = nullptr;
    OrtValue* detOutVal = nullptr;
    if (!ort.Check(ort.api->CreateTensorWithDataAsOrtValue(
            memInfo, detInput.data(), detInput.size() * sizeof(float),
            detShape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &detInVal), res.errorMessage)) {
        cleanup();
        return res;
    }

    const char* detInArr[1] = { detInName.c_str() };
    const char* detOutArr[1] = { detOutName.c_str() };
    bool detOk = ort.Check(ort.api->Run(detSess, nullptr, detInArr, &detInVal, 1, detOutArr, 1, &detOutVal), res.errorMessage);
    ort.api->ReleaseValue(detInVal);
    if (!detOk) {
        if (detOutVal) ort.api->ReleaseValue(detOutVal);
        cleanup();
        return res;
    }

    float* detProb = nullptr;
    if (!ort.Check(ort.api->GetTensorMutableData(detOutVal, reinterpret_cast<void**>(&detProb)), res.errorMessage) || !detProb) {
        ort.api->ReleaseValue(detOutVal);
        cleanup();
        return res;
    }

    std::vector<TextBox> boxes = ExtractDetBoxes(detProb, resizeW, resizeH, kPad, pw, ph, img.width, img.height);
    ort.api->ReleaseValue(detOutVal);

    // 3. REC stage
    constexpr int kRecH = 48;
    const char* recInArr[1] = { recInName.c_str() };
    const char* recOutArr[1] = { recOutName.c_str() };

    std::vector<TextBox> recognizedBoxes;
    recognizedBoxes.reserve(boxes.size());

    for (auto& box : boxes) {
        int cw = box.x1 - box.x0;
        int ch = box.y1 - box.y0;
        if (cw < 2 || ch < 2) continue;

        int resizedW = Clamp(static_cast<int>(std::ceil(static_cast<float>(kRecH) * cw / static_cast<float>(ch))), 8, 2048);
        int tensorW = std::max(48, ((resizedW + 7) / 8) * 8);

        std::vector<uint8_t> cropResized;
        const uint8_t* cropPtr = origBgr.data() + (static_cast<size_t>(box.y0) * img.width + box.x0) * 3;
        BilinearResizeBgr(cropPtr, cw, ch, img.width * 3, resizedW, kRecH, cropResized);

        std::vector<float> recInput(static_cast<size_t>(3) * kRecH * tensorW, 0.0f);
        size_t recPlane = static_cast<size_t>(kRecH) * tensorW;
        for (int y = 0; y < kRecH; ++y) {
            const uint8_t* srcRow = cropResized.data() + static_cast<size_t>(y) * resizedW * 3;
            size_t dstOff = static_cast<size_t>(y) * tensorW;
            for (int x = 0; x < resizedW; ++x) {
                recInput[0 * recPlane + dstOff + x] = (srcRow[x * 3 + 0] / 255.0f - 0.5f) / 0.5f;
                recInput[1 * recPlane + dstOff + x] = (srcRow[x * 3 + 1] / 255.0f - 0.5f) / 0.5f;
                recInput[2 * recPlane + dstOff + x] = (srcRow[x * 3 + 2] / 255.0f - 0.5f) / 0.5f;
            }
        }

        int64_t recShape[4] = { 1, 3, kRecH, tensorW };
        OrtValue* recInVal = nullptr;
        OrtValue* recOutVal = nullptr;
        if (!ort.Check(ort.api->CreateTensorWithDataAsOrtValue(
                memInfo, recInput.data(), recInput.size() * sizeof(float),
                recShape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &recInVal), res.errorMessage)) {
            cleanup();
            return res;
        }

        bool recOk = ort.Check(ort.api->Run(recSess, nullptr, recInArr, &recInVal, 1, recOutArr, 1, &recOutVal), res.errorMessage);
        ort.api->ReleaseValue(recInVal);
        if (!recOk) {
            if (recOutVal) ort.api->ReleaseValue(recOutVal);
            cleanup();
            return res;
        }

        OrtTensorTypeAndShapeInfo* shapeInfo = nullptr;
        size_t dimCount = 0;
        std::vector<int64_t> outDims;
        if (!ort.Check(ort.api->GetTensorTypeAndShape(recOutVal, &shapeInfo), res.errorMessage) ||
            !ort.Check(ort.api->GetDimensionsCount(shapeInfo, &dimCount), res.errorMessage)) {
            if (shapeInfo) ort.api->ReleaseTensorTypeAndShapeInfo(shapeInfo);
            ort.api->ReleaseValue(recOutVal);
            cleanup();
            return res;
        }
        outDims.resize(dimCount);
        ort.Check(ort.api->GetDimensions(shapeInfo, outDims.data(), dimCount), res.errorMessage);
        ort.api->ReleaseTensorTypeAndShapeInfo(shapeInfo);

        float* logits = nullptr;
        ort.Check(ort.api->GetTensorMutableData(recOutVal, reinterpret_cast<void**>(&logits)), res.errorMessage);

        if (logits && dimCount == 3 && outDims[1] > 0 && outDims[2] > 1) {
            int seqLen = static_cast<int>(outDims[1]);
            int numClasses = static_cast<int>(outDims[2]);

            std::wstring text;
            int prevIdx = 0;
            double confSum = 0.0;
            int confCount = 0;

            for (int t = 0; t < seqLen; ++t) {
                const float* row = logits + static_cast<size_t>(t) * numClasses;
                int bestIdx = 0;
                float bestVal = row[0];
                for (int c = 1; c < numClasses; ++c) {
                    if (row[c] > bestVal) {
                        bestVal = row[c];
                        bestIdx = c;
                    }
                }
                if (bestIdx != 0 && bestIdx != prevIdx && static_cast<size_t>(bestIdx) < dict.size()) {
                    text += dict[static_cast<size_t>(bestIdx)];
                    confSum += bestVal;
                    ++confCount;
                }
                prevIdx = bestIdx;
            }

            if (!text.empty() && confCount > 0 && (confSum / confCount) >= 0.35) {
                // Trim leading/trailing spaces
                while (!text.empty() && text.front() == L' ') text.erase(text.begin());
                while (!text.empty() && text.back() == L' ') text.pop_back();
                if (!text.empty()) {
                    box.text = std::move(text);
                    recognizedBoxes.push_back(std::move(box));
                }
            }
        }
        ort.api->ReleaseValue(recOutVal);
    }

    cleanup();

    // 4. Assemble OcrLine & fullText (group horizontally adjacent boxes on same row)
    std::wstring combined;
    size_t idx = 0;
    while (idx < recognizedBoxes.size()) {
        OcrLine ln{};
        const auto& first = recognizedBoxes[idx];
        ln.bounds = { static_cast<float>(first.x0), static_cast<float>(first.y0),
                      static_cast<float>(first.x1), static_cast<float>(first.y1) };
        ln.text = first.text;
        ln.words.push_back({ first.text, ln.bounds });

        int rowTop = first.y0;
        int rowBottom = first.y1;
        int prevRight = first.x1;
        size_t next = idx + 1;

        while (next < recognizedBoxes.size()) {
            const auto& b = recognizedBoxes[next];
            int overlap = std::min(rowBottom, b.y1) - std::max(rowTop, b.y0);
            int minH = std::min(rowBottom - rowTop, b.y1 - b.y0);
            if (overlap > 0 && overlap >= static_cast<int>(0.45f * std::max(1, minH))) {
                int lineH = std::max(1, rowBottom - rowTop);
                if (b.x0 - prevRight > static_cast<int>(0.35f * lineH)) {
                    ln.text += L" ";
                }
                ln.text += b.text;
                RectF wb{ static_cast<float>(b.x0), static_cast<float>(b.y0),
                          static_cast<float>(b.x1), static_cast<float>(b.y1) };
                ln.words.push_back({ b.text, wb });
                ln.bounds.left = std::min(ln.bounds.left, wb.left);
                ln.bounds.top = std::min(ln.bounds.top, wb.top);
                ln.bounds.right = std::max(ln.bounds.right, wb.right);
                ln.bounds.bottom = std::max(ln.bounds.bottom, wb.bottom);
                rowTop = std::min(rowTop, b.y0);
                rowBottom = std::max(rowBottom, b.y1);
                prevRight = b.x1;
                ++next;
            } else {
                break;
            }
        }

        if (!combined.empty()) combined += L"\r\n";
        combined += ln.text;
        res.lines.push_back(std::move(ln));
        idx = next;
    }

    res.fullText = std::move(combined);
    res.languageUsed = L"PP-OCRv4-mobile";
    res.success = true;
    return res;
}

} // namespace lite
