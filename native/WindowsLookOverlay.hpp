#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <cmath>
#include <algorithm>
#include <chrono>

#pragma comment(lib, "gdiplus.lib")

enum class WindowsLookAnimState {
    Looking = 0,
    Found = 1,
    NotFound = 2
};

class WindowsLookOverlay {
public:
    WindowsLookOverlay()
        : _running(false), _closing(false), _state(0), _hwnd(nullptr), _token(0),
          _targetX(0.0f), _targetY(0.0f), _curX(0.0f), _curY(0.0f) {}
    ~WindowsLookOverlay() { Stop(); }

    void Start() {
        if (_running.exchange(true)) return;
        _closing.store(false);
        _targetX.store(0.0f);
        _targetY.store(0.0f);
        _curX = 0.0f;
        _curY = 0.0f;
        _startClock = std::chrono::steady_clock::now();
        _stateClock = _startClock;
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&_token, &input, nullptr);
        _uiThread = std::thread(&WindowsLookOverlay::RunLoop, this);
    }

    void SetState(WindowsLookAnimState newState) {
        _stateClock = std::chrono::steady_clock::now();
        _state.store((int)newState);
        if (newState == WindowsLookAnimState::Found) {
            _targetX.store(0.0f);
            _targetY.store(0.0f);
        }
    }

    void SetFaceOffset(float normX, float normY) {
        _targetX.store(std::clamp(normX, -1.0f, 1.0f));
        _targetY.store(std::clamp(normY, -1.0f, 1.0f));
    }

    void SetHint(const std::wstring& hint) {
        std::lock_guard<std::mutex> lock(_hintMtx);
        _hint = hint;
    }

    void Stop() {
        if (!_running.exchange(false)) return;
        if (_hwnd) PostMessageW(_hwnd, WM_CLOSE, 0, 0);
        if (_uiThread.joinable()) _uiThread.join();
        if (_token) {
            Gdiplus::GdiplusShutdown(_token);
            _token = 0;
        }
    }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static float Ease(float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * t * (t * (6.0f * t - 15.0f) + 10.0f);
    }

    static float SpringEase(float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        if (t >= 1.0f) return 1.0f;
        return 1.0f - std::exp(-7.5f * t) * std::cos(10.5f * t);
    }

    static Gdiplus::PointF Mix(Gdiplus::PointF a, Gdiplus::PointF b, float t) {
        return Gdiplus::PointF(a.X + (b.X - a.X) * t, a.Y + (b.Y - a.Y) * t);
    }

    static void AddIconTile(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius) {
        float d = std::min(radius * 2.0f, std::min(r.Width, r.Height));
        path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
        path.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
        path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
        path.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
        path.CloseFigure();
    }

    static void DrawBrackets(Gdiplus::Graphics& g, Gdiplus::Pen& pen) {
        const float left = 11.5f, top = 11.5f, right = 36.5f, bottom = 36.5f, r = 6.5f, tail = 3.5f;
        Gdiplus::GraphicsPath p;
        p.AddLine(left, top + r + tail, left, top + r);
        p.AddArc(left, top, r * 2.0f, r * 2.0f, 180.0f, 90.0f);
        p.AddLine(left + r, top, left + r + tail, top);

        p.StartFigure();
        p.AddLine(right - r - tail, top, right - r, top);
        p.AddArc(right - r * 2.0f, top, r * 2.0f, r * 2.0f, 270.0f, 90.0f);
        p.AddLine(right, top + r, right, top + r + tail);

        p.StartFigure();
        p.AddLine(right, bottom - r - tail, right, bottom - r);
        p.AddArc(right - r * 2.0f, bottom - r * 2.0f, r * 2.0f, r * 2.0f, 0.0f, 90.0f);
        p.AddLine(right - r, bottom, right - r - tail, bottom);

        p.StartFigure();
        p.AddLine(left + r + tail, bottom, left + r, bottom);
        p.AddArc(left, bottom - r * 2.0f, r * 2.0f, r * 2.0f, 90.0f, 90.0f);
        p.AddLine(left, bottom - r, left, bottom - r - tail);

        g.DrawPath(&pen, &p);
    }

    static void DrawFace(Gdiplus::Graphics& g, float progress, Gdiplus::Color strokeColor, float offX, float offY) {
        float retire = Ease(progress / 0.72f);
        int alpha = (int)std::round(255.0f * (1.0f - retire));
        if (alpha > 0) {
            auto saved = g.Save();
            float shrink = 1.0f - 0.18f * progress;
            g.TranslateTransform(24.0f, 24.0f);
            g.ScaleTransform(shrink, shrink);
            g.TranslateTransform(-24.0f, -24.0f);

            Gdiplus::Color cAlpha((BYTE)alpha, strokeColor.GetR(), strokeColor.GetG(), strokeColor.GetB());
            Gdiplus::Pen face(cAlpha, 2.15f);
            face.SetStartCap(Gdiplus::LineCapRound);
            face.SetEndCap(Gdiplus::LineCapRound);
            face.SetLineJoin(Gdiplus::LineJoinRound);
            DrawBrackets(g, face);

            // Inner facial features with subtle 3D parallax offset
            g.TranslateTransform(offX, offY);

            Gdiplus::Pen eye(cAlpha, 2.35f);
            eye.SetStartCap(Gdiplus::LineCapRound);
            eye.SetEndCap(Gdiplus::LineCapRound);
            eye.SetLineJoin(Gdiplus::LineJoinRound);
            g.DrawLine(&eye, 19.3f, 20.2f, 19.3f, 22.3f);
            g.DrawLine(&eye, 28.7f, 20.2f, 28.7f, 22.3f);

            // Classic Apple Face ID nose bridge L-hook
            Gdiplus::Pen nose(cAlpha, 2.05f);
            nose.SetStartCap(Gdiplus::LineCapRound);
            nose.SetEndCap(Gdiplus::LineCapRound);
            nose.SetLineJoin(Gdiplus::LineJoinRound);
            Gdiplus::GraphicsPath nosePath;
            nosePath.AddLine(24.0f, 20.4f, 24.0f, 24.8f);
            nosePath.AddLine(24.0f, 24.8f, 22.4f, 24.8f);
            g.DrawPath(&nose, &nosePath);

            g.Restore(saved);
        }

        // Smile morphs into crisp Apple Face ID checkmark
        float fOff = (1.0f - progress);
        auto a = Mix(Gdiplus::PointF(19.0f + offX * fOff, 28.2f + offY * fOff), Gdiplus::PointF(15.2f, 23.5f), progress);
        auto mid = Mix(Gdiplus::PointF(24.0f + offX * fOff, 30.8f + offY * fOff), Gdiplus::PointF(21.4f, 30.2f), progress);
        auto d = Mix(Gdiplus::PointF(29.0f + offX * fOff, 28.2f + offY * fOff), Gdiplus::PointF(33.2f, 17.2f), progress);

        Gdiplus::Pen mouth(strokeColor, 2.15f + 0.35f * progress);
        mouth.SetStartCap(Gdiplus::LineCapRound);
        mouth.SetEndCap(Gdiplus::LineCapRound);
        mouth.SetLineJoin(Gdiplus::LineJoinRound);

        if (progress >= 1.0f) {
            g.DrawLine(&mouth, a, mid);
            g.DrawLine(&mouth, mid, d);
            return;
        }

        Gdiplus::GraphicsPath curve;
        curve.AddBezier(
            a,
            Mix(Gdiplus::PointF(20.4f + offX * fOff, 30.0f + offY * fOff), Gdiplus::PointF(17.2f, 25.7f), progress),
            Mix(Gdiplus::PointF(22.3f + offX * fOff, 30.8f + offY * fOff), Gdiplus::PointF(19.3f, 28.0f), progress),
            mid
        );
        curve.AddBezier(
            mid,
            Mix(Gdiplus::PointF(25.7f + offX * fOff, 30.8f + offY * fOff), Gdiplus::PointF(25.3f, 25.8f), progress),
            Mix(Gdiplus::PointF(27.6f + offX * fOff, 30.0f + offY * fOff), Gdiplus::PointF(29.2f, 21.5f), progress),
            d
        );
        g.DrawPath(&mouth, &curve);
    }

    void RenderFrame(HWND hwnd, int width, int height) {
        HDC screenDC = GetDC(nullptr);
        HDC memDC = CreateCompatibleDC(screenDC);

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP hBmp = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ oldBmp = SelectObject(memDC, hBmp);

        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        // Smooth 60fps low-pass interpolation for live face parallax
        float tx = _targetX.load();
        float ty = _targetY.load();
        _curX += (tx - _curX) * 0.18f;
        _curY += (ty - _curY) * 0.18f;

        auto now = std::chrono::steady_clock::now();
        float totalMs = std::chrono::duration<float, std::milli>(now - _startClock).count();
        float stateMs = std::chrono::duration<float, std::milli>(now - _stateClock).count();

        const float CanvasWidth = 300.0f, CanvasHeight = 148.0f;
        float scale = std::min(width / CanvasWidth, height / CanvasHeight);
        g.TranslateTransform((width - CanvasWidth * scale) / 2.0f, (height - CanvasHeight * scale) / 2.0f);
        g.ScaleTransform(scale, scale);

        // Damped spring overshoot on entrance (70px -> 96px)
        float tShape = SpringEase(totalMs / 340.0f);
        float side = 70.0f + 26.0f * tShape;
        float cx = CanvasWidth / 2.0f, cy = 54.0f;

        WindowsLookAnimState st = (WindowsLookAnimState)_state.load();
        float progress = (st == WindowsLookAnimState::Found) ? Ease(stateMs / 360.0f) : 0.0f;

        float pulse = (1.0f - std::cos(totalMs * 2.0f * 3.14159265f / 1900.0f)) * 0.5f;

        // Subtle confirmation ring ripple on match
        if (st == WindowsLookAnimState::Found && progress > 0.0f) {
            float ringExpand = 14.0f * progress;
            BYTE ringAlpha = (BYTE)std::round(110.0f * (1.0f - progress));
            if (ringAlpha > 0) {

float rSide = side + ringExpand;
Gdiplus::RectF rFrame(cx - rSide / 2.0f, cy - rSide / 2.0f, rSide, rSide);
Gdiplus::GraphicsPath rOutline;
AddIconTile(rOutline, rFrame, rSide * (34.0f / 96.0f));
Gdiplus::Pen ringPen(Gdiplus::Color(ringAlpha, 125, 245, 185), 2.0f);
g.DrawPath(&ringPen, &rOutline);
}
}
Gdiplus::RectF frame(cx - side / 2.0f, cy - side / 2.0f, side, side);
Gdiplus::GraphicsPath outline;
AddIconTile(outline, frame, side * (34.0f / 96.0f));
// Blend stroke & rim color smoothly from cyan -> Apple emerald-mint on verification
BYTE rCol = (BYTE)std::round((172.0f + 24.0f * pulse) * (1.0f - progress) + 115.0f * progress);
BYTE gCol = (BYTE)std::round((234.0f + 12.0f * pulse) * (1.0f - progress) + 245.0f * progress);
BYTE bCol = (BYTE)std::round(255.0f * (1.0f - progress) + 178.0f * progress);
BYTE haloAlpha = (BYTE)(12 + 22 * pulse);
BYTE rimAlpha = (BYTE)(28 + 44 * pulse + 30 * progress);
Gdiplus::Pen boxHalo(Gdiplus::Color(haloAlpha, rCol, gCol, bCol), 3.2f);
g.DrawPath(&boxHalo, &outline);
Gdiplus::SolidBrush blackBrush(Gdiplus::Color(246, 10, 10, 12));
g.FillPath(&blackBrush, &outline);
Gdiplus::Pen boxRim(Gdiplus::Color(rimAlpha, rCol, gCol, bCol), 1.15f);
g.DrawPath(&boxRim, &outline);
float shake = 0.0f;
if (st == WindowsLookAnimState::NotFound) {
float t = std::clamp(stateMs / 420.0f, 0.0f, 1.0f);
float envelope = std::sin(3.14159265f * t) * (1.0f - t);
shake = 4.4f * std::sin(t * 3.14159265f * 6.0f) * envelope;
}
Gdiplus::Color strokeColor(255, rCol, gCol, bCol);
float glyph = side * (104.0f / 96.0f);
Gdiplus::RectF bounds(cx - glyph / 2.0f, cy - glyph / 2.0f, glyph, glyph);
auto saved = g.Save();
g.TranslateTransform(bounds.X, bounds.Y);
g.ScaleTransform(bounds.Width / 48.0f, bounds.Height / 48.0f);
g.TranslateTransform(shake, 0.0f);
DrawFace(g, progress, strokeColor, _curX * 2.4f, _curY * 2.0f);
g.Restore(saved);
std::wstring currentHint;
{
std::lock_guard<std::mutex> lock(_hintMtx);
currentHint = _hint;
}
std::wstring statusCaption = L"Looking for your face.";
if (st == WindowsLookAnimState::Found) statusCaption = L"Face verified";
else if (st == WindowsLookAnimState::NotFound) statusCaption = L"Face not recognized";
else if (!currentHint.empty()) statusCaption = currentHint;
Gdiplus::FontFamily ff(L"Segoe UI");
Gdiplus::Font font(&ff, 14.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
Gdiplus::StringFormat fmt;
fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
Gdiplus::RectF shadowRect(0.0f, 114.0f, 300.0f, 24.0f);
Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(210, 0, 0, 0));
g.DrawString(statusCaption.c_str(), -1, &font, shadowRect, &fmt, &shadowBrush);
Gdiplus::RectF textRect(0.0f, 113.0f, 300.0f, 24.0f);
Gdiplus::SolidBrush txtBrush(Gdiplus::Color(255, 255, 255, 255));
g.DrawString(statusCaption.c_str(), -1, &font, textRect, &fmt, &txtBrush);
POINT ptSrc{ 0, 0 };
SIZE wndSize{ width, height };
BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
UpdateLayeredWindow(hwnd, screenDC, nullptr, &wndSize, memDC, &ptSrc, 0, &blend, ULW_ALPHA);
SelectObject(memDC, oldBmp);
DeleteObject(hBmp);
DeleteDC(memDC);
ReleaseDC(nullptr, screenDC);
}
void RunLoop() {
WNDCLASSEXW wc{};
wc.cbSize = sizeof(wc);
wc.lpfnWndProc = WndProc;
wc.hInstance = GetModuleHandleW(nullptr);
wc.lpszClassName = L"WindowsLookLockGlyphClass";
RegisterClassExW(&wc);
UINT dpi = GetDpiForSystem();
float dpiScale = dpi / 96.0f;
int width = (int)std::round(300.0f * dpiScale);
int height = (int)std::round(148.0f * dpiScale);
int screenW = GetSystemMetrics(SM_CXSCREEN);
int x = (screenW - width) / 2;
int y = (int)std::round(12.0f * dpiScale);
_hwnd = CreateWindowExW(
WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
wc.lpszClassName, L"", WS_POPUP,
x, y, width, height, nullptr, nullptr, wc.lpszClassName ? wc.hInstance : nullptr, nullptr
);
ShowWindow(_hwnd, SW_SHOWNOACTIVATE);
MSG msg{};
while (_running.load()) {
while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
if (msg.message == WM_QUIT) { _running.store(false); break; }
TranslateMessage(&msg);
DispatchMessageW(&msg);
}
if (!_running.load()) break;
RenderFrame(_hwnd, width, height);
Sleep(16);
}
if (_hwnd) { DestroyWindow(_hwnd); _hwnd = nullptr; }
}
std::atomic_bool _running;
std::atomic_bool _closing;
std::atomic_int _state;
std::atomic<float> _targetX;
std::atomic<float> _targetY;
float _curX;
float _curY;
HWND _hwnd;
ULONG_PTR _token;
std::thread _uiThread;
std::mutex _hintMtx;
std::wstring _hint;
std::chrono::steady_clock::time_point _startClock;
std::chrono::steady_clock::time_point _stateClock;
std::chrono::steady_clock::time_point _closeClock;
};

