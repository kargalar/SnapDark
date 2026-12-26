#include "Updater.h"

#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <iomanip>
#include <sstream>
#include <thread>
#include <vector>

#ifndef APP_VERSION_WSTR
#define APP_VERSION_WSTR L"1.0.0"
#endif

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace Updater {

namespace {

constexpr wchar_t kReleasesApiUrl[] = L"https://api.github.com/repos/kargalar/SnapDark/releases/latest";
constexpr wchar_t kAssetExeName[]   = L"SnapDark.exe";
constexpr wchar_t kAssetShaName[]   = L"SnapDark.exe.sha256";
constexpr wchar_t kSplashClass[]    = L"SnapDark_UpdateSplash";

constexpr UINT WM_APP_UPD_PROGRESS = WM_APP + 210;
constexpr UINT WM_APP_UPD_DONE     = WM_APP + 211;

template <typename T>
void safeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

D2D1_COLOR_F hexColor(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f,
                        ((rgb >> 8) & 0xFF) / 255.0f,
                        (rgb & 0xFF) / 255.0f, a);
}

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
    bool valid() const { return h != nullptr; }
};

std::wstring GetCurrentExePath() {
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) return L"";
        if (len < path.size()) {
            path.resize(len);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring ToLowerAscii(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::wstring UserAgentString() {
    return std::wstring(L"SnapDark/") + GetCurrentVersion();
}

WinHttpHandle OpenHttpSession(DWORD timeoutMs) {
    std::wstring ua = UserAgentString();
    HINTERNET h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h) {
        h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (h) {
        WinHttpSetTimeouts(h, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                           static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
        }
    }
    return WinHttpHandle(h);
}

struct ParsedUrl {
    std::wstring host;
    std::wstring pathAndQuery;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool isHttps = true;
    bool valid = false;
};

ParsedUrl CrackUrl(const std::wstring& url) {
    ParsedUrl out;
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength  = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        return out;
    }
    if (!uc.lpszHostName || uc.dwHostNameLength == 0) return out;
    out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
    if (uc.lpszUrlPath && uc.dwUrlPathLength > 0) {
        out.pathAndQuery.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    } else {
        out.pathAndQuery = L"/";
    }
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0) {
        out.pathAndQuery.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    out.port = uc.nPort;
    out.isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    out.valid = true;
    return out;
}

bool HttpGetText(const std::wstring& url, DWORD timeoutMs, std::string& outBody, DWORD* outStatus = nullptr) {
    ParsedUrl pu = CrackUrl(url);
    if (!pu.valid || !pu.isHttps) return false;

    WinHttpHandle hSession = OpenHttpSession(timeoutMs);
    if (!hSession.valid()) return false;

    WinHttpHandle hConnect(WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0));
    if (!hConnect.valid()) return false;

    WinHttpHandle hRequest(WinHttpOpenRequest(hConnect, L"GET", pu.pathAndQuery.c_str(),
                                              nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
    if (!hRequest.valid()) return false;

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    const wchar_t* headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        return false;
    }
    if (!WinHttpReceiveResponse(hRequest, nullptr)) {
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (outStatus) *outStatus = statusCode;
    if (statusCode != 200) return false;

    outBody.clear();
    constexpr size_t kMaxBodyBytes = 1024 * 1024; // 1 MB safety cap for API JSON
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        if (outBody.size() + avail > kMaxBodyBytes) return false;
        size_t oldSize = outBody.size();
        outBody.resize(oldSize + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, outBody.data() + oldSize, avail, &read)) return false;
        outBody.resize(oldSize + read);
        if (read == 0) break;
    }
    return !outBody.empty();
}

// --- Minimal, strict JSON scanner helpers ---

void SkipWs(const std::string& j, size_t& pos) {
    while (pos < j.size() && (j[pos] == ' ' || j[pos] == '\t' || j[pos] == '\r' || j[pos] == '\n')) {
        ++pos;
    }
}

bool ParseJsonString(const std::string& j, size_t& pos, std::string& out) {
    SkipWs(j, pos);
    if (pos >= j.size() || j[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < j.size()) {
        char c = j[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= j.size()) return false;
            char esc = j[pos++];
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
                if (pos + 4 > j.size()) return false;
                unsigned int code = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = j[pos++];
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= static_cast<unsigned int>(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned int>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned int>(h - 'A' + 10);
                    else return false;
                }
                if (code < 0x80) {
                    out.push_back(static_cast<char>(code));
                } else if (code < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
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

bool SkipJsonValue(const std::string& j, size_t& pos) {
    SkipWs(j, pos);
    if (pos >= j.size()) return false;
    char c = j[pos];
    if (c == '"') {
        std::string dummy;
        return ParseJsonString(j, pos, dummy);
    }
    if (c == '{' || c == '[') {
        char open = c;
        char close = (c == '{') ? '}' : ']';
        int depth = 1;
        ++pos;
        while (pos < j.size() && depth > 0) {
            if (j[pos] == '"') {
                std::string dummy;
                if (!ParseJsonString(j, pos, dummy)) return false;
                continue;
            }
            if (j[pos] == open) ++depth;
            else if (j[pos] == close) --depth;
            ++pos;
        }
        return depth == 0;
    }
    while (pos < j.size() && j[pos] != ',' && j[pos] != '}' && j[pos] != ']' &&
           j[pos] != ' ' && j[pos] != '\t' && j[pos] != '\r' && j[pos] != '\n') {
        ++pos;
    }
    return true;
}

bool FindTopLevelField(const std::string& j, size_t objStart, size_t objEnd,
                       const char* targetKey, size_t& outValStart, size_t& outValEnd) {
    size_t pos = objStart;
    SkipWs(j, pos);
    if (pos >= objEnd || j[pos] != '{') return false;
    ++pos;
    while (pos < objEnd) {
        SkipWs(j, pos);
        if (pos >= objEnd || j[pos] == '}') return false;
        std::string key;
        if (!ParseJsonString(j, pos, key)) return false;
        SkipWs(j, pos);
        if (pos >= objEnd || j[pos] != ':') return false;
        ++pos;
        SkipWs(j, pos);
        size_t valStart = pos;
        if (!SkipJsonValue(j, pos)) return false;
        size_t valEnd = pos;
        if (key == targetKey) {
            outValStart = valStart;
            outValEnd = valEnd;
            return true;
        }
        SkipWs(j, pos);
        if (pos < objEnd && j[pos] == ',') ++pos;
    }
    return false;
}

bool GetObjectStringField(const std::string& j, size_t objStart, size_t objEnd,
                          const char* key, std::string& out) {
    size_t vs = 0, ve = 0;
    if (!FindTopLevelField(j, objStart, objEnd, key, vs, ve)) return false;
    size_t p = vs;
    return ParseJsonString(j, p, out);
}

bool GetObjectBoolField(const std::string& j, size_t objStart, size_t objEnd,
                        const char* key, bool& out) {
    size_t vs = 0, ve = 0;
    if (!FindTopLevelField(j, objStart, objEnd, key, vs, ve)) return false;
    std::string tok = j.substr(vs, ve - vs);
    if (tok == "true") { out = true; return true; }
    if (tok == "false") { out = false; return true; }
    return false;
}

bool GetObjectUint64Field(const std::string& j, size_t objStart, size_t objEnd,
                          const char* key, uint64_t& out) {
    size_t vs = 0, ve = 0;
    if (!FindTopLevelField(j, objStart, objEnd, key, vs, ve)) return false;
    try {
        out = std::stoull(j.substr(vs, ve - vs));
        return true;
    } catch (...) {
        return false;
    }
}

bool IsValidHexSha256(const std::wstring& s) {
    if (s.size() != 64) return false;
    for (wchar_t c : s) {
        bool ok = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        if (!ok) return false;
    }
    return true;
}

bool ComputeFileSha256(const std::wstring& filePath, std::wstring& outHex) {
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        DWORD hashObjLen = 0, cbData = 0, hashLen = 0;
        if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjLen),
                              sizeof(hashObjLen), &cbData, 0) == 0 &&
            BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen),
                              sizeof(hashLen), &cbData, 0) == 0 &&
            hashLen == 32) {
            std::vector<BYTE> hashObj(hashObjLen);
            std::vector<BYTE> digest(hashLen);
            if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjLen, nullptr, 0, 0) == 0) {
                std::vector<BYTE> buf(65536);
                DWORD bytesRead = 0;
                bool readOk = true;
                while (ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr)) {
                    if (bytesRead == 0) break;
                    if (BCryptHashData(hHash, buf.data(), bytesRead, 0) != 0) {
                        readOk = false;
                        break;
                    }
                }
                if (readOk && BCryptFinishHash(hHash, digest.data(), hashLen, 0) == 0) {
                    static const wchar_t kHex[] = L"0123456789abcdef";
                    outHex.clear();
                    outHex.reserve(64);
                    for (BYTE b : digest) {
                        outHex.push_back(kHex[(b >> 4) & 0xF]);
                        outHex.push_back(kHex[b & 0xF]);
                    }
                    ok = true;
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }

    CloseHandle(hFile);
    return ok;
}

bool ValidateDownloadedExecutable(const std::wstring& filePath, uint64_t expectedSize,
                                  const std::wstring& expectedSha256, std::wstring& outErr) {
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        outErr = L"Downloaded file could not be opened.";
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 65536) {
        CloseHandle(hFile);
        outErr = L"Downloaded file is incomplete or invalid.";
        return false;
    }

    if (expectedSize > 0 && static_cast<uint64_t>(fileSize.QuadPart) != expectedSize) {
        CloseHandle(hFile);
        outErr = L"Downloaded file size mismatch.";
        return false;
    }

    BYTE header[2] = {};
    DWORD read = 0;
    bool hdrOk = ReadFile(hFile, header, 2, &read, nullptr) && read == 2 && header[0] == 'M' && header[1] == 'Z';
    CloseHandle(hFile);

    if (!hdrOk) {
        outErr = L"Downloaded file is not a valid Windows executable.";
        return false;
    }

    if (IsValidHexSha256(expectedSha256)) {
        std::wstring actualSha;
        if (!ComputeFileSha256(filePath, actualSha) ||
            ToLowerAscii(actualSha) != ToLowerAscii(expectedSha256)) {
            outErr = L"SHA-256 checksum verification failed.";
            return false;
        }
    }

    return true;
}

// --- Direct2D Update Splash Window ---

struct SplashState {
    HWND hwnd = nullptr;
    ID2D1Factory* d2dFactory = nullptr;
    IDWriteFactory* dwriteFactory = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    IDWriteTextFormat* fontTitle = nullptr;
    IDWriteTextFormat* fontBody = nullptr;
    IDWriteTextFormat* fontSmall = nullptr;
    IDWriteTextFormat* fontSmallRight = nullptr;

    std::wstring currentVersion;
    std::wstring latestVersion;
    std::atomic<uint64_t> downloadedBytes{0};
    std::atomic<uint64_t> totalBytes{0};
    std::atomic<int> phase{0}; // 0=Downloading, 1=Verifying, 2=Installing
    std::atomic<bool> done{false};
    bool windowClosed = false;
    bool success = false;
    std::wstring errorMsg;

    void initD2D() {
        if (!hwnd) return;
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory);
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(&dwriteFactory));
        if (!d2dFactory || !dwriteFactory) return;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(static_cast<UINT32>(rc.right - rc.left),
                                     static_cast<UINT32>(rc.bottom - rc.top));
        d2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd, sz),
            &rt);

        auto makeFont = [&](float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align) {
            IDWriteTextFormat* f = nullptr;
            dwriteFactory->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                            size, L"en-US", &f);
            if (!f) {
                dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, weight,
                                                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                size, L"en-US", &f);
            }
            if (f) {
                f->SetTextAlignment(align);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
            return f;
        };

        fontTitle = makeFont(16.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
        fontBody = makeFont(12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
        fontSmall = makeFont(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fontSmallRight = makeFont(11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    void cleanupD2D() {
        safeRelease(fontSmallRight);
        safeRelease(fontSmall);
        safeRelease(fontBody);
        safeRelease(fontTitle);
        safeRelease(rt);
        safeRelease(dwriteFactory);
        safeRelease(d2dFactory);
    }
};

void PaintSplash(SplashState* st) {
    if (!st || !st->rt) return;

    UINT dpi = GetDpiForWindow(st->hwnd);
    if (dpi == 0) dpi = 96;
    st->rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));

    st->rt->BeginDraw();
    D2D1_SIZE_F sz = st->rt->GetSize();

    // Neutral dark SnapDark palette
    st->rt->Clear(hexColor(0x0F0F0F));

    ID2D1SolidColorBrush* bBorder = nullptr;
    ID2D1SolidColorBrush* bPrimary = nullptr;
    ID2D1SolidColorBrush* bSecondary = nullptr;
    ID2D1SolidColorBrush* bMuted = nullptr;
    ID2D1SolidColorBrush* bTrack = nullptr;
    ID2D1SolidColorBrush* bAccent = nullptr;

    st->rt->CreateSolidColorBrush(hexColor(0x343434), &bBorder);
    st->rt->CreateSolidColorBrush(hexColor(0xF5F5F5), &bPrimary);
    st->rt->CreateSolidColorBrush(hexColor(0xD4D4D4), &bSecondary);
    st->rt->CreateSolidColorBrush(hexColor(0x969696), &bMuted);
    st->rt->CreateSolidColorBrush(hexColor(0x262626), &bTrack);
    st->rt->CreateSolidColorBrush(hexColor(0x4F8CFF), &bAccent);

    if (bBorder) {
        st->rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 10.0f, 10.0f),
            bBorder, 1.0f);
    }

    if (st->fontTitle && bPrimary) {
        st->rt->DrawTextW(L"SnapDark", 8, st->fontTitle,
                          D2D1::RectF(20.0f, 16.0f, sz.width - 150.0f, 40.0f), bPrimary);
    }

    std::wstring verBadge = L"v" + st->currentVersion + L" \u2192 v" + st->latestVersion;
    if (st->fontSmall && bAccent) {
        st->rt->DrawTextW(verBadge.c_str(), static_cast<UINT32>(verBadge.size()), st->fontSmall,
                          D2D1::RectF(sz.width - 165.0f, 18.0f, sz.width - 20.0f, 38.0f), bAccent);
    }

    int ph = st->phase.load(std::memory_order_relaxed);
    std::wstring statusText;
    if (ph == 0) statusText = L"Downloading update...";
    else if (ph == 1) statusText = L"Verifying update...";
    else statusText = L"Installing update...";

    uint64_t dl = st->downloadedBytes.load(std::memory_order_relaxed);
    uint64_t tot = st->totalBytes.load(std::memory_order_relaxed);
    float frac = 0.0f;
    std::wstring rightText;
    if (ph >= 1) {
        frac = 1.0f;
        rightText = L"100%";
    } else if (tot > 0) {
        frac = std::clamp(static_cast<float>(static_cast<double>(dl) / static_cast<double>(tot)), 0.0f, 1.0f);
        int pct = static_cast<int>(frac * 100.0f + 0.5f);
        std::wostringstream oss;
        oss << std::fixed << std::setprecision(1)
            << (static_cast<double>(dl) / (1024.0 * 1024.0)) << L" / "
            << (static_cast<double>(tot) / (1024.0 * 1024.0)) << L" MB (" << pct << L"%)";
        rightText = oss.str();
    } else if (dl > 0) {
        std::wostringstream oss;
        oss << std::fixed << std::setprecision(1) << (static_cast<double>(dl) / (1024.0 * 1024.0)) << L" MB";
        rightText = oss.str();
    }

    if (st->fontBody && bSecondary) {
        st->rt->DrawTextW(statusText.c_str(), static_cast<UINT32>(statusText.size()), st->fontBody,
                          D2D1::RectF(20.0f, 50.0f, sz.width - 155.0f, 70.0f), bSecondary);
    }
    if (!rightText.empty() && st->fontSmallRight && bMuted) {
        st->rt->DrawTextW(rightText.c_str(), static_cast<UINT32>(rightText.size()), st->fontSmallRight,
                          D2D1::RectF(sz.width - 170.0f, 50.0f, sz.width - 20.0f, 70.0f), bMuted);
    }

    D2D1_RECT_F track = D2D1::RectF(20.0f, 82.0f, sz.width - 20.0f, 92.0f);
    if (bTrack) {
        st->rt->FillRoundedRectangle(D2D1::RoundedRect(track, 5.0f, 5.0f), bTrack);
    }
    if (frac > 0.0f && bAccent) {
        float fillW = std::max(10.0f, (track.right - track.left) * frac);
        D2D1_RECT_F fill = D2D1::RectF(track.left, track.top,
                                       std::min(track.right, track.left + fillW), track.bottom);
        st->rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 5.0f, 5.0f), bAccent);
    }

    safeRelease(bAccent);
    safeRelease(bTrack);
    safeRelease(bMuted);
    safeRelease(bSecondary);
    safeRelease(bPrimary);
    safeRelease(bBorder);

    st->rt->EndDraw();
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<SplashState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        PaintSplash(st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_APP_UPD_PROGRESS:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_APP_UPD_DONE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) st->windowClosed = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool DownloadFileToPath(const std::wstring& url, const std::wstring& destPath,
                        uint64_t expectedTotal, SplashState* splash, std::wstring& outErr) {
    ParsedUrl pu = CrackUrl(url);
    if (!pu.valid || !pu.isHttps) {
        outErr = L"Invalid download URL.";
        return false;
    }

    WinHttpHandle hSession = OpenHttpSession(15000);
    if (!hSession.valid()) {
        outErr = L"Failed to initialize HTTP session.";
        return false;
    }

    WinHttpHandle hConnect(WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0));
    if (!hConnect.valid()) {
        outErr = L"Could not connect to download server.";
        return false;
    }

    WinHttpHandle hRequest(WinHttpOpenRequest(hConnect, L"GET", pu.pathAndQuery.c_str(),
                                              nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
    if (!hRequest.valid()) {
        outErr = L"Failed to create download request.";
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        outErr = L"Failed to receive update response.";
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (statusCode != 200) {
        outErr = L"Download server returned an error.";
        return false;
    }

    uint64_t totalLen = expectedTotal;
    wchar_t lenBuf[64] = {};
    DWORD lenBufBytes = sizeof(lenBuf);
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, lenBuf, &lenBufBytes, WINHTTP_NO_HEADER_INDEX)) {
        try {
            uint64_t cl = std::stoull(lenBuf);
            if (cl > 0) totalLen = cl;
        } catch (...) {}
    }
    if (splash) splash->totalBytes.store(totalLen, std::memory_order_relaxed);

    HANDLE hFile = CreateFileW(destPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        outErr = L"No write permission in application folder.";
        return false;
    }

    std::vector<BYTE> buf(65536);
    uint64_t totalRead = 0;
    ULONGLONG lastUiTick = 0;
    bool writeOk = true;

    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
            writeOk = false;
            break;
        }
        if (avail == 0) break;

        DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, buf.data(), toRead, &read)) {
            writeOk = false;
            break;
        }
        if (read == 0) break;

        DWORD written = 0;
        if (!WriteFile(hFile, buf.data(), read, &written, nullptr) || written != read) {
            writeOk = false;
            break;
        }
        totalRead += read;

        if (splash) {
            splash->downloadedBytes.store(totalRead, std::memory_order_relaxed);
            ULONGLONG now = GetTickCount64();
            if (now - lastUiTick >= 40) {
                lastUiTick = now;
                if (splash->hwnd) PostMessageW(splash->hwnd, WM_APP_UPD_PROGRESS, 0, 0);
            }
        }
    }

    FlushFileBuffers(hFile);
    CloseHandle(hFile);

    if (!writeOk || totalRead == 0) {
        DeleteFileW(destPath.c_str());
        outErr = L"Download was interrupted.";
        return false;
    }
    if (splash && splash->hwnd) {
        PostMessageW(splash->hwnd, WM_APP_UPD_PROGRESS, 0, 0);
    }
    return true;
}

bool PerformDownloadVerifyAndSwap(const UpdateInfo& info, SplashState* splash, std::wstring& outErr) {
    std::wstring exePath = GetCurrentExePath();
    if (exePath.empty()) {
        outErr = L"Could not locate current executable.";
        return false;
    }
    std::wstring newPath = exePath + L".new";
    std::wstring oldPath = exePath + L".old";

    DeleteFileW(newPath.c_str());

    // 1. Download new binary
    if (!DownloadFileToPath(info.downloadUrl, newPath, info.assetSize, splash, outErr)) {
        return false;
    }

    // 2. Verify (optionally fetch .sha256 sidecar if API digest wasn't provided)
    if (splash) {
        splash->phase.store(1, std::memory_order_relaxed);
        if (splash->hwnd) PostMessageW(splash->hwnd, WM_APP_UPD_PROGRESS, 0, 0);
    }

    std::wstring expectedSha = info.expectedSha256;
    if (!IsValidHexSha256(expectedSha) && !info.sha256Url.empty()) {
        std::string shaBody;
        if (HttpGetText(info.sha256Url, 5000, shaBody)) {
            std::wstring w = Utf8ToWide(shaBody);
            std::wstring token;
            for (wchar_t c : w) {
                if (iswspace(c)) break;
                token.push_back(c);
            }
            if (IsValidHexSha256(token)) {
                expectedSha = ToLowerAscii(token);
            }
        }
    }

    if (!ValidateDownloadedExecutable(newPath, info.assetSize, expectedSha, outErr)) {
        DeleteFileW(newPath.c_str());
        return false;
    }

    // 3. Atomic-style rename swap (Windows allows renaming a running .exe)
    if (splash) {
        splash->phase.store(2, std::memory_order_relaxed);
        if (splash->hwnd) PostMessageW(splash->hwnd, WM_APP_UPD_PROGRESS, 0, 0);
    }

    DeleteFileW(oldPath.c_str());
    if (!MoveFileExW(exePath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(newPath.c_str());
        outErr = L"Could not replace current executable.";
        return false;
    }

    if (!MoveFileExW(newPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(oldPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(newPath.c_str());
        outErr = L"Could not finalize executable swap.";
        return false;
    }

    return true;
}

} // namespace

std::wstring GetCurrentVersion() {
    return APP_VERSION_WSTR;
}

SemVer ParseSemVer(const std::wstring& text) {
    SemVer v;
    size_t i = 0;
    while (i < text.size() && (text[i] == L' ' || text[i] == L'v' || text[i] == L'V')) ++i;
    if (i >= text.size() || !iswdigit(text[i])) return v;

    auto readNum = [&](int& out) -> bool {
        if (i >= text.size() || !iswdigit(text[i])) return false;
        int val = 0;
        while (i < text.size() && iswdigit(text[i])) {
            val = val * 10 + (text[i] - L'0');
            ++i;
        }
        out = val;
        return true;
    };

    if (!readNum(v.major)) return v;
    if (i < text.size() && text[i] == L'.') {
        ++i;
        if (!readNum(v.minor)) return v;
    }
    if (i < text.size() && text[i] == L'.') {
        ++i;
        if (!readNum(v.patch)) return v;
    }
    v.valid = true;
    return v;
}

void CleanupOldBinary(bool waitRetries) {
    std::wstring exePath = GetCurrentExePath();
    if (exePath.empty()) return;
    std::wstring oldPath = exePath + L".old";
    std::wstring newPath = exePath + L".new";

    DeleteFileW(newPath.c_str());
    if (GetFileAttributesW(oldPath.c_str()) == INVALID_FILE_ATTRIBUTES) return;

    if (DeleteFileW(oldPath.c_str())) return;

    if (waitRetries) {
        std::thread([oldPath]() {
            for (int i = 0; i < 30; ++i) {
                Sleep(150);
                if (DeleteFileW(oldPath.c_str()) ||
                    GetFileAttributesW(oldPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    break;
                }
            }
        }).detach();
    }
}

CheckStatus CheckForUpdate(UpdateInfo& outInfo, DWORD timeoutMs) {
    outInfo = UpdateInfo{};
    outInfo.currentVersion = GetCurrentVersion();

    std::string body;
    DWORD status = 0;
    if (!HttpGetText(kReleasesApiUrl, timeoutMs, body, &status)) {
        outInfo.errorMessage = L"Could not reach GitHub Releases.";
        return CheckStatus::NetworkError;
    }

    size_t rootStart = 0;
    SkipWs(body, rootStart);
    if (rootStart >= body.size() || body[rootStart] != '{') {
        outInfo.errorMessage = L"Invalid release response.";
        return CheckStatus::ParseError;
    }
    size_t rootEnd = body.size();

    bool isDraft = false;
    bool isPrerelease = false;
    GetObjectBoolField(body, rootStart, rootEnd, "draft", isDraft);
    GetObjectBoolField(body, rootStart, rootEnd, "prerelease", isPrerelease);
    if (isDraft || isPrerelease) {
        return CheckStatus::UpToDate;
    }

    std::string tagUtf8;
    if (!GetObjectStringField(body, rootStart, rootEnd, "tag_name", tagUtf8) || tagUtf8.empty()) {
        outInfo.errorMessage = L"Release tag not found.";
        return CheckStatus::ParseError;
    }

    outInfo.tagName = Utf8ToWide(tagUtf8);
    SemVer latest = ParseSemVer(outInfo.tagName);
    SemVer current = ParseSemVer(outInfo.currentVersion);
    if (!latest.valid || !current.valid) {
        outInfo.errorMessage = L"Invalid version format.";
        return CheckStatus::ParseError;
    }

    std::wostringstream verOss;
    verOss << latest.major << L"." << latest.minor << L"." << latest.patch;
    outInfo.latestVersion = verOss.str();

    if (!(latest > current)) {
        outInfo.available = false;
        return CheckStatus::UpToDate;
    }

    size_t assetsStart = 0, assetsEnd = 0;
    if (!FindTopLevelField(body, rootStart, rootEnd, "assets", assetsStart, assetsEnd) ||
        assetsStart >= assetsEnd || body[assetsStart] != '[') {
        outInfo.errorMessage = L"Release assets not found.";
        return CheckStatus::ParseError;
    }

    size_t pos = assetsStart + 1;
    while (pos < assetsEnd) {
        SkipWs(body, pos);
        if (pos >= assetsEnd || body[pos] == ']') break;
        size_t elemStart = pos;
        if (!SkipJsonValue(body, pos)) break;
        size_t elemEnd = pos;

        if (body[elemStart] == '{') {
            std::string nameUtf8;
            if (GetObjectStringField(body, elemStart, elemEnd, "name", nameUtf8)) {
                std::wstring wname = Utf8ToWide(nameUtf8);
                if (_wcsicmp(wname.c_str(), kAssetExeName) == 0) {
                    std::string dlUrlUtf8;
                    if (GetObjectStringField(body, elemStart, elemEnd, "browser_download_url", dlUrlUtf8)) {
                        outInfo.downloadUrl = Utf8ToWide(dlUrlUtf8);
                    }
                    GetObjectUint64Field(body, elemStart, elemEnd, "size", outInfo.assetSize);

                    std::string digestUtf8;
                    if (GetObjectStringField(body, elemStart, elemEnd, "digest", digestUtf8)) {
                        std::wstring wdig = Utf8ToWide(digestUtf8);
                        if (wdig.rfind(L"sha256:", 0) == 0) {
                            wdig = wdig.substr(7);
                        }
                        if (IsValidHexSha256(wdig)) {
                            outInfo.expectedSha256 = ToLowerAscii(wdig);
                        }
                    }
                } else if (_wcsicmp(wname.c_str(), kAssetShaName) == 0) {
                    std::string shaUrlUtf8;
                    if (GetObjectStringField(body, elemStart, elemEnd, "browser_download_url", shaUrlUtf8)) {
                        outInfo.sha256Url = Utf8ToWide(shaUrlUtf8);
                    }
                }
            }
        }

        SkipWs(body, pos);
        if (pos < assetsEnd && body[pos] == ',') ++pos;
    }

    if (outInfo.downloadUrl.empty()) {
        outInfo.errorMessage = L"Executable asset not found in release.";
        return CheckStatus::ParseError;
    }

    outInfo.available = true;
    return CheckStatus::UpdateAvailable;
}

bool DownloadAndStageUpdate(const UpdateInfo& info, bool showProgressUi, std::wstring* outError) {
    if (!info.available || info.downloadUrl.empty()) return false;

    if (!showProgressUi) {
        std::wstring err;
        bool ok = PerformDownloadVerifyAndSwap(info, nullptr, err);
        if (outError) *outError = err;
        return ok;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_APPSTARTING);
    wc.lpszClassName = kSplashClass;
    RegisterClassExW(&wc);

    SplashState st;
    st.currentVersion = info.currentVersion;
    st.latestVersion = info.latestVersion;
    st.totalBytes.store(info.assetSize, std::memory_order_relaxed);

    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    HDC screenDC = GetDC(nullptr);
    float scale = static_cast<float>(GetDeviceCaps(screenDC, LOGPIXELSX)) / 96.0f;
    ReleaseDC(nullptr, screenDC);
    if (scale < 0.5f) scale = 1.0f;

    int wPx = static_cast<int>(380.0f * scale + 0.5f);
    int hPx = static_cast<int>(116.0f * scale + 0.5f);
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - wPx) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - hPx) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                kSplashClass, L"SnapDark Update",
                                WS_POPUP | WS_VISIBLE,
                                x, y, wPx, hPx, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        std::wstring err;
        bool ok = PerformDownloadVerifyAndSwap(info, nullptr, err);
        if (outError) *outError = err;
        return ok;
    }

    st.hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));

    // Rounded corners (Win11) + subtle shadow
    int corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    MARGINS shadow{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);

    st.initD2D();
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    std::thread worker([&]() {
        std::wstring err;
        bool ok = PerformDownloadVerifyAndSwap(info, &st, err);
        st.success = ok;
        st.errorMsg = err;
        st.done.store(true, std::memory_order_release);
        PostMessageW(hwnd, WM_APP_UPD_DONE, 0, 0);
    });

    MSG msg;
    while (!st.windowClosed && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (worker.joinable()) worker.join();
    st.cleanupD2D();

    if (outError) *outError = st.errorMsg;
    return st.success;
}

bool LaunchUpdatedExecutable(const std::wstring& preservedArgs) {
    std::wstring exePath = GetCurrentExePath();
    if (exePath.empty()) return false;

    std::wstring cmdLine = L"\"" + exePath + L"\"";
    if (!preservedArgs.empty()) {
        cmdLine += L" " + preservedArgs;
    }
    cmdLine += L" --skip-update --cleanup-old";

    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exePath.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace Updater
