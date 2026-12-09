#pragma once

#include <velo/Image.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace unison {

// Zero-disk-I/O file/folder icon cache.
// On Windows, queries SHGetFileInfoW with SHGFI_USEFILEATTRIBUTES (extension/attribute lookup only,
// never touches the filesystem) and caches each icon as a velo::Image for the lifetime of the view.
class ShellIconCache {
public:
    std::shared_ptr<velo::Image> folderIcon() {
        if (!folder_) {
#ifdef _WIN32
            folder_ = loadWinShellIcon(L"folder", FILE_ATTRIBUTE_DIRECTORY);
#endif
            if (!folder_) folder_ = fallbackFolderSvg();
        }
        return folder_;
    }

    std::shared_ptr<velo::Image> genericFileIcon() {
        if (!genericFile_) {
#ifdef _WIN32
            genericFile_ = loadWinShellIcon(L"file", FILE_ATTRIBUTE_NORMAL);
#endif
            if (!genericFile_) genericFile_ = fallbackFileSvg();
        }
        return genericFile_;
    }

    std::shared_ptr<velo::Image> iconFor(std::string_view type, std::string_view filename) {
        if (type == "dir") return folderIcon();
        if (filename.empty()) return genericFileIcon();

        std::string ext = extractLowerExt(filename);
        if (ext.empty()) return genericFileIcon();

        auto it = byExt_.find(ext);
        if (it != byExt_.end()) return it->second;

        std::shared_ptr<velo::Image> img;
#ifdef _WIN32
        std::wstring query = L"a";
        for (char c : ext) query.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
        img = loadWinShellIcon(query.c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
        if (!img) img = genericFileIcon();
        byExt_.emplace(ext, img);
        return img;
    }

private:
    static std::string extractLowerExt(std::string_view name) {
        size_t dot = name.rfind('.');
        if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size()) return {};
        // Cap extension length so odd filenames don't bloat the cache
        if (name.size() - dot > 12) return {};
        std::string ext;
        ext.reserve(name.size() - dot);
        for (size_t i = dot; i < name.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(name[i]);
            if (c == '/' || c == '\\' || c == ':') return {};
            ext.push_back(static_cast<char>(std::tolower(c)));
        }
        return ext;
    }

    static std::shared_ptr<velo::Image> fallbackFolderSvg() {
        constexpr std::string_view kSvg =
            R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">)"
            R"(<path fill="#F3C14B" stroke="#C89323" stroke-width="1.2" d="M2.5 6.5A2 2 0 0 1 4.5 4.5H9.6L11.6 6.8H19.5A2 2 0 0 1 21.5 8.8V17.5A2 2 0 0 1 19.5 19.5H4.5A2 2 0 0 1 2.5 17.5Z"/>)"
            R"(</svg>)";
        try {
            return velo::Image::fromSvg(kSvg);
        } catch (const std::exception&) {
            return nullptr;
        }
    }

    static std::shared_ptr<velo::Image> fallbackFileSvg() {
        constexpr std::string_view kSvg =
            R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">)"
            R"(<path fill="#F5F7FA" stroke="#7A8699" stroke-width="1.4" d="M5.5 3.5H14L18.5 8V20.5H5.5Z"/>)"
            R"(<path fill="#D8E0EB" stroke="#7A8699" stroke-width="1.2" d="M14 3.5V8H18.5Z"/>)"
            R"(</svg>)";
        try {
            return velo::Image::fromSvg(kSvg);
        } catch (const std::exception&) {
            return nullptr;
        }
    }

#ifdef _WIN32
    static std::shared_ptr<velo::Image> loadWinShellIcon(const wchar_t* nameOrExt, DWORD fileAttrs) {
        SHFILEINFOW sfi{};
        DWORD flags = SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES;
        if (!SHGetFileInfoW(nameOrExt, fileAttrs, &sfi, sizeof(sfi), flags) || !sfi.hIcon) {
            return nullptr;
        }
        auto img = hiconToImage(sfi.hIcon);
        DestroyIcon(sfi.hIcon);
        return img;
    }

    static std::shared_ptr<velo::Image> hiconToImage(HICON hIcon) {
        ICONINFO ii{};
        if (!GetIconInfo(hIcon, &ii)) return nullptr;

        BITMAP bm{};
        int w = 16;
        int h = 16;
        if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) > 0) {
            w = bm.bmWidth;
            h = bm.bmHeight;
        } else if (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof(bm), &bm) > 0) {
            w = bm.bmWidth;
            h = bm.bmHeight / 2;
        }
        if (w <= 0 || h <= 0 || w > 128 || h > 128) {
            if (ii.hbmColor) DeleteObject(ii.hbmColor);
            if (ii.hbmMask) DeleteObject(ii.hbmMask);
            return nullptr;
        }

        SDL_Surface* surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
        if (!surf) {
            if (ii.hbmColor) DeleteObject(ii.hbmColor);
            if (ii.hbmMask) DeleteObject(ii.hbmMask);
            return nullptr;
        }

        HDC hdc = GetDC(nullptr);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = w;
        bmi.bmiHeader.biHeight      = -h; // top-down
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        std::vector<uint32_t> colorBits(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
        bool gotColor = ii.hbmColor && GetDIBits(hdc, ii.hbmColor, 0, static_cast<UINT>(h), colorBits.data(), &bmi,
                                                 DIB_RGB_COLORS) > 0;

        bool hasNonZeroAlpha = false;
        if (gotColor) {
            for (uint32_t px : colorBits) {
                if ((px >> 24) != 0) {
                    hasNonZeroAlpha = true;
                    break;
                }
            }
        }

        std::vector<uint32_t> maskBits;
        if (!hasNonZeroAlpha && ii.hbmMask) {
            maskBits.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
            GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(h), maskBits.data(), &bmi, DIB_RGB_COLORS);
        }

        ReleaseDC(nullptr, hdc);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);

        if (!gotColor) {
            SDL_DestroySurface(surf);
            return nullptr;
        }

        auto* dst = static_cast<uint8_t*>(surf->pixels);
        for (int y = 0; y < h; ++y) {
            uint8_t* row = dst + static_cast<size_t>(y) * static_cast<size_t>(surf->pitch);
            for (int x = 0; x < w; ++x) {
                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                const uint32_t c = colorBits[idx];
                uint8_t b        = static_cast<uint8_t>(c & 0xFF);
                uint8_t g        = static_cast<uint8_t>((c >> 8) & 0xFF);
                uint8_t r        = static_cast<uint8_t>((c >> 16) & 0xFF);
                uint8_t a        = static_cast<uint8_t>((c >> 24) & 0xFF);
                if (!hasNonZeroAlpha) {
                    const uint32_t m = maskBits.empty() ? 0u : maskBits[idx];
                    a                = ((m & 0x00FFFFFFu) != 0) ? 0u : 255u;
                }
                row[x * 4 + 0] = r;
                row[x * 4 + 1] = g;
                row[x * 4 + 2] = b;
                row[x * 4 + 3] = a;
            }
        }

        std::shared_ptr<velo::Image> img;
        try {
            img = velo::Image::fromSurface(surf);
        } catch (const std::exception&) {
            img = nullptr;
        }
        SDL_DestroySurface(surf);
        return img;
    }
#endif

    std::shared_ptr<velo::Image> folder_;
    std::shared_ptr<velo::Image> genericFile_;
    std::unordered_map<std::string, std::shared_ptr<velo::Image>> byExt_;
};

} // namespace unison
