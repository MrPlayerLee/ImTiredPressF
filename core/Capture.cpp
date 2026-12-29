#include "../shared/Diagnostics.h"
#include "Common_OpenCV.h"

namespace
{
    // Destruction also runs when OpenCV allocation/conversion throws.
    struct CaptureResources
    {
        HWND window = nullptr;
        HDC windowDC = nullptr;
        HDC memoryDC = nullptr;
        HBITMAP bitmap = nullptr;
        HGDIOBJ previous = nullptr;
        bool selected = false;

        ~CaptureResources()
        {
            if (selected) SelectObject(memoryDC, previous);
            if (memoryDC) DeleteDC(memoryDC);
            if (bitmap) DeleteObject(bitmap);
            if (windowDC) ReleaseDC(window, windowDC);
        }

        bool Deselect()
        {
            HGDIOBJ result = SelectObject(memoryDC, previous);
            if (!result || result == HGDI_ERROR)
            {
                ITPF_DIAG("capture.deselect bitmap", GetLastError());
                return false;
            }
            selected = false;
            return true;
        }
    };

    bool ConvertBitmapToMat(HDC dc, HBITMAP bitmap, int width, int height,
                            cv::Mat& outputImage)
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        cv::Mat image(height, width, CV_8UC4);
        // GetDIBits requires the bitmap to be deselected from all DCs.
        SetLastError(ERROR_SUCCESS);
        int rows = GetDIBits(dc, bitmap, 0, static_cast<UINT>(height), image.data,
                             &info, DIB_RGB_COLORS);
        if (rows != height)
        {
            DWORD error = GetLastError();
            char event[128]{};
            sprintf_s(event, "capture.GetDIBits size=%dx%d copiedRows=%d", width, height, rows);
            Diagnostics::Write(event, error);
            return false;
        }
        cv::cvtColor(image, outputImage, cv::COLOR_BGRA2GRAY);
        return true;
    }
}

namespace Capture
{
    bool CaptureClient(HWND hwnd, cv::Mat& outputImage, bool* blank)
    {
        outputImage.release();
        if (blank) *blank = false;
        if (!hwnd || !IsWindow(hwnd)) { ITPF_DIAG("capture.invalid window", ERROR_INVALID_WINDOW_HANDLE); return false; }
        RECT rect{};
        if (!GetClientRect(hwnd, &rect)) { ITPF_DIAG("capture.GetClientRect",GetLastError());return false; }
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0) { ITPF_DIAG("capture.empty client area", 0); return false; }

        CaptureResources resources;
        resources.window = hwnd;
        resources.windowDC = GetDC(hwnd);
        if (!resources.windowDC) { ITPF_DIAG("capture.GetDC",GetLastError());return false; }
        resources.memoryDC = CreateCompatibleDC(resources.windowDC);
        if (!resources.memoryDC) { ITPF_DIAG("capture.CreateCompatibleDC",GetLastError());return false; }
        resources.bitmap = CreateCompatibleBitmap(resources.windowDC, width, height);
        if (!resources.bitmap) { ITPF_DIAG("capture.CreateCompatibleBitmap",GetLastError());return false; }
        // Some windows acknowledge WM_PRINT without drawing anything. Never
        // interpret an untouched bitmap as an absent end-of-dialogue prompt.
        // Each attempt targets this HWND, even when another window covers it.
        bool gotFrame = false;
        for (int pass = 0; pass < 3; ++pass)
        {
            resources.previous = SelectObject(resources.memoryDC, resources.bitmap);
            if (!resources.previous || resources.previous == HGDI_ERROR)
            { ITPF_DIAG("capture.SelectObject",GetLastError()); return false; }
            resources.selected = true;
            if (!PatBlt(resources.memoryDC, 0, 0, width, height, BLACKNESS)) return false;
            const BOOL ok = pass == 2
                ? BitBlt(resources.memoryDC, 0, 0, width, height, resources.windowDC, 0, 0, SRCCOPY)
                : PrintWindow(hwnd, resources.memoryDC, PW_CLIENTONLY | (pass == 1 ? PW_RENDERFULLCONTENT : 0));
            if (!ok) { ITPF_DIAG("capture.window render failed",GetLastError()); }
            if (!resources.Deselect()) return false;
            if (!ok || !ConvertBitmapToMat(resources.windowDC, resources.bitmap, width, height, outputImage))
                continue;
            gotFrame = true;
            double low, high;
            cv::minMaxLoc(outputImage, &low, &high);
            if (high <= low) continue;
            if (pass == 1) { ITPF_DIAG("capture.recovered full content", 0); }
            if (pass == 2) { ITPF_DIAG("capture.recovered window DC", 0); }
            return true;
        }
        if (blank) *blank = gotFrame;
        return gotFrame;
    }
}
