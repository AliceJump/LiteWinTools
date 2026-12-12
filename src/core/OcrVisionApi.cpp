#include "core/OcrVisionApi.h"
#include "core/ImageCodec.h"
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>

namespace lite {

namespace {

std::string Base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b0 = data[i];
        uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(triple >> 18) & 0x3F]);
        out.push_back(kTbl[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTbl[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTbl[triple & 0x3F] : '=');
    }
    return out;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

void AppendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool ParseHex4(const std::string& s, size_t pos, uint32_t& outVal) {
    if (pos + 4 > s.size()) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = s[pos + i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
        else return false;
    }
    outVal = v;
    return true;
}

bool ParseJsonStringAt(const std::string& json, size_t& pos, std::string& out) {
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= json.size()) return false;
            char esc = json[pos++];
            switch (esc) {
            case '"':  out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/'); break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u': {
                uint32_t u1 = 0;
                if (!ParseHex4(json, pos, u1)) return false;
                pos += 4;
                if (u1 >= 0xD800 && u1 <= 0xDBFF && pos + 6 <= json.size() &&
                    json[pos] == '\\' && json[pos + 1] == 'u') {
                    uint32_t u2 = 0;
                    if (ParseHex4(json, pos + 2, u2) && u2 >= 0xDC00 && u2 <= 0xDFFF) {
                        pos += 6;
                        uint32_t cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
                        AppendUtf8CodePoint(out, cp);
                        break;
                    }
                }
                AppendUtf8CodePoint(out, u1);
                break;
            }
            default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void SkipWs(const std::string& s, size_t& pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
}

// Recursive-descent JSON value skipper (RFC 8259 compliant, depth-bounded)
bool SkipJsonValue(const std::string& json, size_t& pos, int depth = 0) {
    if (depth > 64) return false;
    SkipWs(json, pos);
    if (pos >= json.size()) return false;
    char c = json[pos];
    if (c == '"') {
        std::string dummy;
        return ParseJsonStringAt(json, pos, dummy);
    }
    if (c == '{') {
        ++pos;
        SkipWs(json, pos);
        if (pos < json.size() && json[pos] == '}') { ++pos; return true; }
        while (pos < json.size()) {
            SkipWs(json, pos);
            std::string k;
            if (!ParseJsonStringAt(json, pos, k)) return false;
            SkipWs(json, pos);
            if (pos >= json.size() || json[pos] != ':') return false;
            ++pos;
            if (!SkipJsonValue(json, pos, depth + 1)) return false;
            SkipWs(json, pos);
            if (pos >= json.size()) return false;
            if (json[pos] == '}') { ++pos; return true; }
            if (json[pos] != ',') return false;
            ++pos;
        }
        return false;
    }
    if (c == '[') {
        ++pos;
        SkipWs(json, pos);
        if (pos < json.size() && json[pos] == ']') { ++pos; return true; }
        while (pos < json.size()) {
            if (!SkipJsonValue(json, pos, depth + 1)) return false;
            SkipWs(json, pos);
            if (pos >= json.size()) return false;
            if (json[pos] == ']') { ++pos; return true; }
            if (json[pos] != ',') return false;
            ++pos;
        }
        return false;
    }
    if (json.compare(pos, 4, "true") == 0) { pos += 4; return true; }
    if (json.compare(pos, 5, "false") == 0) { pos += 5; return true; }
    if (json.compare(pos, 4, "null") == 0) { pos += 4; return true; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        ++pos;
        while (pos < json.size()) {
            char n = json[pos];
            if ((n >= '0' && n <= '9') || n == '.' || n == 'e' || n == 'E' || n == '+' || n == '-') ++pos;
            else break;
        }
        return true;
    }
    return false;
}

// Finds direct top-level member `key` in the JSON object starting at `objPos` (`{`), returning value start pos
bool FindObjectMember(const std::string& json, size_t objPos, const std::string& key, size_t& outValPos) {
    size_t pos = objPos;
    SkipWs(json, pos);
    if (pos >= json.size() || json[pos] != '{') return false;
    ++pos;
    SkipWs(json, pos);
    if (pos < json.size() && json[pos] == '}') return false;
    while (pos < json.size()) {
        SkipWs(json, pos);
        std::string curKey;
        if (!ParseJsonStringAt(json, pos, curKey)) return false;
        SkipWs(json, pos);
        if (pos >= json.size() || json[pos] != ':') return false;
        ++pos;
        SkipWs(json, pos);
        if (curKey == key) {
            outValPos = pos;
            return true;
        }
        if (!SkipJsonValue(json, pos)) return false;
        SkipWs(json, pos);
        if (pos >= json.size() || json[pos] == '}') return false;
        if (json[pos] != ',') return false;
        ++pos;
    }
    return false;
}

// Extracts choices[0].message.content (string or multi-part array [{"type":"text","text":"..."}])
bool ExtractVisionContent(const std::string& json, std::string& outUtf8) {
    outUtf8.clear();
    size_t root = 0;
    SkipWs(json, root);
    if (root >= json.size() || json[root] != '{') return false;

    size_t choicesPos = 0;
    size_t msgObjPos = 0;
    if (FindObjectMember(json, root, "choices", choicesPos) && choicesPos < json.size() && json[choicesPos] == '[') {
        size_t elemPos = choicesPos + 1;
        SkipWs(json, elemPos);
        if (elemPos >= json.size() || json[elemPos] != '{') return false;
        if (!FindObjectMember(json, elemPos, "message", msgObjPos)) {
            // Some endpoints return choices[0].text directly
            size_t txtPos = 0;
            if (FindObjectMember(json, elemPos, "text", txtPos) && txtPos < json.size() && json[txtPos] == '"') {
                return ParseJsonStringAt(json, txtPos, outUtf8);
            }
            return false;
        }
    } else if (!FindObjectMember(json, root, "message", msgObjPos)) {
        return false;
    }

    size_t contentPos = 0;
    if (!FindObjectMember(json, msgObjPos, "content", contentPos)) {
        return false;
    }
    if (contentPos < json.size() && json[contentPos] == '"') {
        return ParseJsonStringAt(json, contentPos, outUtf8);
    }
    if (contentPos < json.size() && json[contentPos] == '[') {
        size_t pos = contentPos + 1;
        SkipWs(json, pos);
        bool anyPart = false;
        while (pos < json.size() && json[pos] != ']') {
            if (json[pos] == '{') {
                size_t textPos = 0;
                if (FindObjectMember(json, pos, "text", textPos) && textPos < json.size() && json[textPos] == '"') {
                    std::string part;
                    if (ParseJsonStringAt(json, textPos, part)) {
                        if (anyPart && !outUtf8.empty() && !part.empty() && outUtf8.back() != '\n' && part.front() != '\n') {
                            outUtf8.push_back('\n');
                        }
                        outUtf8 += part;
                        anyPart = true;
                    }
                }
            } else if (json[pos] == '"') {
                std::string part;
                size_t p2 = pos;
                if (ParseJsonStringAt(json, p2, part)) {
                    outUtf8 += part;
                    anyPart = true;
                }
            }
            if (!SkipJsonValue(json, pos)) break;
            SkipWs(json, pos);
            if (pos < json.size() && json[pos] == ',') {
                ++pos;
                SkipWs(json, pos);
            }
        }
        return anyPart;
    }
    return false;
}

std::wstring SanitizeHeaderToken(std::wstring s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch == L'\r' || ch == L'\n') continue;
        out.push_back(ch);
    }
    while (!out.empty() && (out.front() == L' ' || out.front() == L'\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
    return out;
}

std::wstring TrimOuterCodeFence(std::wstring text) {
    auto trimWs = [](std::wstring& s) {
        while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r' || s.front() == L'\n')) {
            s.erase(s.begin());
        }
        while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n')) {
            s.pop_back();
        }
    };
    trimWs(text);
    if (text.size() >= 6 && text.compare(0, 3, L"```") == 0 && text.compare(text.size() - 3, 3, L"```") == 0) {
        size_t firstNl = text.find(L'\n');
        if (firstNl != std::wstring::npos && firstNl + 1 < text.size() - 3) {
            text = text.substr(firstNl + 1, text.size() - 3 - (firstNl + 1));
            trimWs(text);
        }
    }
    return text;
}

std::wstring NormalizeCrLf(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') {
            if (i + 1 < s.size() && s[i + 1] == L'\n') ++i;
            out += L"\r\n";
        } else if (s[i] == L'\n') {
            out += L"\r\n";
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

struct WinHttpCloseGuard {
    HINTERNET h = nullptr;
    ~WinHttpCloseGuard() { if (h) WinHttpCloseHandle(h); }
};

} // namespace

OcrResult OcrVisionApi::Recognize(const PixelBuffer& img, const OcrOptions& opts) {
    OcrResult res{};
    res.tierUsed = OcrTier::TierD_VisionApi;
    res.engineName = L"D·视觉API";

    if (!img.Valid()) {
        res.errorMessage = L"无效的图像数据";
        return res;
    }
    if (opts.apiUrl.empty()) {
        res.errorMessage = L"尚未配置 Tier D 视觉 API：请在 settings.ini 的 [Ocr] 中填写 ApiUrl (兼容 OpenAI /v1/chat/completions 或本地 Ollama)";
        return res;
    }

    // Prepare opaque RGB/BGRA image capped at 2048px longest side
    PixelBuffer work = img.ToStraightAlphaCopy();
    for (int y = 0; y < work.height; ++y) {
        uint8_t* p = work.Row(y);
        for (int x = 0; x < work.width; ++x, p += 4) {
            uint32_t a = p[3];
            if (a < 255) {
                uint32_t inv = 255 - a;
                p[0] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[0] * a + 255 * inv + 127) / 255));
                p[1] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[1] * a + 255 * inv + 127) / 255));
                p[2] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[2] * a + 255 * inv + 127) / 255));
                p[3] = 255;
            }
        }
    }
    work.premultiplied = false; // opaque pixels: straight == premul, avoids extra copy in EncodePngToMemory

    int maxSide = std::max(work.width, work.height);
    if (maxSide > 2048) {
        double s = 2048.0 / static_cast<double>(maxSide);
        int nw = std::max(1, static_cast<int>(std::lround(work.width * s)));
        int nh = std::max(1, static_cast<int>(std::lround(work.height * s)));
        PixelBuffer resized;
        if (ImageCodec::ResizePixels(work, nw, nh, resized)) {
            work = std::move(resized);
        }
    }

    std::vector<uint8_t> pngBytes;
    if (!ImageCodec::EncodePngToMemory(work, pngBytes) || pngBytes.empty()) {
        res.errorMessage = L"PNG 编码失败";
        return res;
    }
    std::string b64 = Base64Encode(pngBytes.data(), pngBytes.size());

    std::string modelUtf8 = WideToUtf8(opts.apiModel.empty() ? L"gpt-4o-mini" : opts.apiModel);
    std::wstring promptW = opts.apiPrompt.empty()
        ? L"请准确提取图片中的所有文字，保持原有换行、标点和代码缩进格式。仅输出识别出的纯文本，不要添加额外解释或Markdown代码块标记。"
        : opts.apiPrompt;
    std::string promptUtf8 = WideToUtf8(promptW);

    std::string body;
    body.reserve(b64.size() + promptUtf8.size() + 256);
    body += "{\"model\":\"" + JsonEscape(modelUtf8) + "\",\"temperature\":0,\"messages\":[{\"role\":\"user\",\"content\":[";
    body += "{\"type\":\"text\",\"text\":\"" + JsonEscape(promptUtf8) + "\"},";
    body += "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/png;base64," + b64 + "\"}}";
    body += "]}]}";

    // Parse URL (normalize trailing /v1 -> /v1/chat/completions for convenience)
    std::wstring apiUrl = SanitizeHeaderToken(opts.apiUrl);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(apiUrl.c_str(), static_cast<DWORD>(apiUrl.size()), 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS)) {
        res.errorMessage = L"Tier D ApiUrl 格式无效 (仅支持 http/https): " + apiUrl;
        return res;
    }

    WinHttpCloseGuard hSession{ WinHttpOpen(L"LiteWinTools-OCR/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
    if (!hSession.h) {
        res.errorMessage = L"WinHttpOpen 初始化失败";
        return res;
    }

    int timeoutMs = Clamp(opts.apiTimeoutMs, 3000, 120000);
    WinHttpSetTimeouts(hSession.h, 8000, 10000, timeoutMs, timeoutMs);

    WinHttpCloseGuard hConnect{ WinHttpConnect(hSession.h, hostBuf, uc.nPort, 0) };
    if (!hConnect.h) {
        res.errorMessage = L"无法连接视觉 API 主机: " + std::wstring(hostBuf);
        return res;
    }

    DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    std::wstring reqPath = (pathBuf[0] != L'\0') ? std::wstring(pathBuf) : std::wstring(L"/v1/chat/completions");
    if (reqPath == L"/" || reqPath.empty()) reqPath = L"/v1/chat/completions";
    else if (reqPath == L"/v1" || reqPath == L"/v1/") reqPath = L"/v1/chat/completions";

    WinHttpCloseGuard hReq{ WinHttpOpenRequest(hConnect.h, L"POST", reqPath.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags) };
    if (!hReq.h) {
        res.errorMessage = L"WinHttpOpenRequest 失败";
        return res;
    }

    std::wstring headers = L"Content-Type: application/json\r\n";
    std::wstring cleanKey = SanitizeHeaderToken(opts.apiKey);
    if (!cleanKey.empty()) {
        headers += L"Authorization: Bearer " + cleanKey + L"\r\n";
    }
    WinHttpAddRequestHeaders(hReq.h, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_ADDREQ_FLAG_ADD);

    if (!WinHttpSendRequest(hReq.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            body.data(), static_cast<DWORD>(body.size()),
                            static_cast<DWORD>(body.size()), 0)) {
        DWORD err = GetLastError();
        res.errorMessage = L"发送视觉 API 请求失败 (错误码 " + std::to_wstring(err) + L")";
        return res;
    }

    if (!WinHttpReceiveResponse(hReq.h, nullptr)) {
        DWORD err = GetLastError();
        res.errorMessage = L"接收视觉 API 响应超时或失败 (错误码 " + std::to_wstring(err) + L")";
        return res;
    }

    DWORD statusCode = 0;
    DWORD statusSz = sizeof(statusCode);
    WinHttpQueryHeaders(hReq.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        nullptr, &statusCode, &statusSz, WINHTTP_NO_HEADER_INDEX);

    constexpr size_t kMaxRespBytes = 4 * 1024 * 1024; // 4 MB safety cap
    std::string respUtf8;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq.h, &avail) || avail == 0) break;
        if (respUtf8.size() >= kMaxRespBytes) {
            res.errorMessage = L"视觉 API 响应体超过 4 MB 上限";
            return res;
        }
        DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, kMaxRespBytes - respUtf8.size()));
        size_t oldSz = respUtf8.size();
        respUtf8.resize(oldSz + toRead);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hReq.h, respUtf8.data() + oldSz, toRead, &readBytes)) break;
        respUtf8.resize(oldSz + readBytes);
        if (readBytes == 0) break;
    }

    if (statusCode < 200 || statusCode >= 300) {
        std::wstring snippet = Utf8ToWide(respUtf8.substr(0, 240));
        res.errorMessage = L"视觉 API 返回 HTTP " + std::to_wstring(statusCode) +
                           (snippet.empty() ? L"" : (L": " + snippet));
        return res;
    }

    std::string contentUtf8;
    if (!ExtractVisionContent(respUtf8, contentUtf8)) {
        res.errorMessage = L"无法解析视觉 API 返回的 choices[0].message.content";
        return res;
    }

    std::wstring cleanW = NormalizeCrLf(TrimOuterCodeFence(Utf8ToWide(contentUtf8)));
    res.fullText = cleanW;
    res.languageUsed = opts.apiModel.empty() ? L"vision-api" : opts.apiModel;
    res.hasAccurateBounds = false; // Vision LLMs return plain text without pixel word boxes
    res.success = true;

    // Build proportional OcrLine bounds for overlay/editor visualization
    std::vector<std::wstring> splitLines;
    size_t start = 0;
    while (start <= cleanW.size()) {
        size_t pos = cleanW.find(L"\r\n", start);
        if (pos == std::wstring::npos) {
            std::wstring part = cleanW.substr(start);
            if (!part.empty()) splitLines.push_back(std::move(part));
            break;
        } else {
            std::wstring part = cleanW.substr(start, pos - start);
            if (!part.empty()) splitLines.push_back(std::move(part));
            start = pos + 2;
        }
    }

    if (!splitLines.empty()) {
        float imgW = static_cast<float>(img.width);
        float imgH = static_cast<float>(img.height);
        float rowH = imgH / static_cast<float>(splitLines.size());
        for (size_t i = 0; i < splitLines.size(); ++i) {
            OcrLine ol{};
            ol.text = splitLines[i];
            ol.bounds = { 4.0f, i * rowH + 2.0f, std::max(8.0f, imgW - 4.0f), (i + 1) * rowH - 2.0f };
            ol.words.push_back({ ol.text, ol.bounds });
            res.lines.push_back(std::move(ol));
        }
    }
    return res;
}

} // namespace lite
