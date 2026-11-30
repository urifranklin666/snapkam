#include "placeholder.h"

#include <windows.h>

#include <cstring>

namespace snapkam {

void drawPlaceholder(uint8_t *dib, int width, int height)
{
    if (!dib || width <= 0 || height <= 0)
        return;
    const size_t stride = (size_t(width) * 3 + 3) & ~size_t(3);
    // The background first, so that a failure below still leaves a clean picture.
    for (int y = 0; y < height; ++y) {
        uint8_t *row = dib + stride * size_t(y);
        for (int x = 0; x < width; ++x) {
            row[x * 3] = 0x12;
            row[x * 3 + 1] = 0x10;
            row[x * 3 + 2] = 0x0e;
        }
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height; // bottom-up, as the DIB handed to apps
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap || !bits) {
        if (dc)
            DeleteDC(dc);
        return;
    }
    std::memcpy(bits, dib, stride * size_t(height));
    HGDIOBJ previousBitmap = SelectObject(dc, bitmap);
    HFONT font = CreateFontW(-(height / 20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS,
                             L"Segoe UI");
    HGDIOBJ previousFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0xe6, 0xe9, 0xec));
    RECT area{0, 0, width, height};
    DrawTextW(dc, L"Start the virtual camera in SnapKam", -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    std::memcpy(dib, bits, stride * size_t(height));
    if (previousFont)
        SelectObject(dc, previousFont);
    if (font)
        DeleteObject(font);
    SelectObject(dc, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

} // namespace snapkam
