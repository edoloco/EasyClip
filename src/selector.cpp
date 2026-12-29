#include "selector.h"
#include <windowsx.h>
#include <algorithm>
#include <cwchar>

namespace {

constexpr int MINIMO = 128;   // algunos codificadores no aceptan videos más chicos
constexpr COLORREF VERDE = RGB(15, 127, 69);

struct Seleccion {
    int x, y, an, al;                       // escritorio virtual
    HDC claro, oscuro, armado;
    POINT inicio = {}, fin = {};
    bool arrastrando = false, listo = false, aceptado = false, muyChica = false;
    RECT rect() const {
        return {std::min(inicio.x, fin.x), std::min(inicio.y, fin.y), std::max(inicio.x, fin.x), std::max(inicio.y, fin.y)};
    }
};

HDC copiaDe(HDC origen, int x, int y, int an, int al) {
    HDC pantalla = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(pantalla);
    SelectObject(dc, CreateCompatibleBitmap(pantalla, an, al));
    BitBlt(dc, 0, 0, an, al, origen ? origen : pantalla, x, y, SRCCOPY);
    ReleaseDC(nullptr, pantalla);
    return dc;
}

void borrarCopia(HDC dc) {
    HGDIOBJ b = GetCurrentObject(dc, OBJ_BITMAP);
    DeleteDC(dc);
    DeleteObject(b);
}

void cartel(HDC dc, const wchar_t* t, int cx, int cy, int px) {   // texto blanco sobre verde, centrado en (cx, cy)
    HFONT f = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ viejo = SelectObject(dc, f);
    SIZE s;
    GetTextExtentPoint32W(dc, t, int(wcslen(t)), &s);
    RECT r = {cx - s.cx / 2 - px, cy - s.cy / 2 - px / 2, cx + s.cx / 2 + px, cy + s.cy / 2 + px / 2};
    HBRUSH b = CreateSolidBrush(VERDE);
    FillRect(dc, &r, b);
    DeleteObject(b);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, viejo);
    DeleteObject(f);
}

void armar(Seleccion& s) {
    BitBlt(s.armado, 0, 0, s.an, s.al, s.oscuro, 0, 0, SRCCOPY);
    // Tamaño de letra según la pantalla principal
    int px = std::max(16, GetSystemMetrics(SM_CYSCREEN) / 54);
    if (s.arrastrando) {
        RECT r = s.rect();
        BitBlt(s.armado, r.left, r.top, r.right - r.left, r.bottom - r.top, s.claro, r.left, r.top, SRCCOPY);
        HBRUSH b = CreateSolidBrush(VERDE);
        RECT m = r;
        for (int i = 0; i < 3; ++i) { InflateRect(&m, 1, 1); FrameRect(s.armado, &m, b); }
        DeleteObject(b);
        wchar_t t[40];
        swprintf(t, 40, L"%ld × %ld", r.right - r.left, r.bottom - r.top);
        int cy = r.bottom + px * 2 < s.al ? r.bottom + px + 8 : r.bottom - px - 8;
        cartel(s.armado, t, std::clamp<int>((r.left + r.right) / 2, px * 5, s.an - px * 5), cy, px * 3 / 4);
    } else {
        cartel(s.armado, s.muyChica ? L"Esa parte es muy chica. Arrastra una más grande" : L"Arrastra para elegir qué parte grabar. Esc para cancelar",
               GetSystemMetrics(SM_CXSCREEN) / 2 - s.x, GetSystemMetrics(SM_CYSCREEN) / 8 - s.y, px);
    }
}

LRESULT CALLBACK procesar(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* s = reinterpret_cast<Seleccion*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!s) return DefWindowProcW(h, m, w, l);
    POINT p = {std::clamp<LONG>(GET_X_LPARAM(l), 0, s->an), std::clamp<LONG>(GET_Y_LPARAM(l), 0, s->al)};
    switch (m) {
    case WM_LBUTTONDOWN:
        SetCapture(h);
        s->inicio = s->fin = p;
        s->arrastrando = true;
        break;
    case WM_MOUSEMOVE:
        if (!s->arrastrando) return 0;
        s->fin = p;
        break;
    case WM_LBUTTONUP: {
        if (!s->arrastrando) return 0;
        s->fin = p;
        RECT r = s->rect();
        if (r.right - r.left >= MINIMO && r.bottom - r.top >= MINIMO) s->listo = s->aceptado = true;
        else { s->arrastrando = false; s->muyChica = true; }
        ReleaseCapture();
        break;
    }
    case WM_CAPTURECHANGED:
        if (s->listo || !s->arrastrando) return 0;
        s->arrastrando = false;
        break;
    case WM_RBUTTONDOWN:
    case WM_CLOSE:
        s->listo = true;
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) s->listo = true;
        return 0;
    case WM_DPICHANGED:
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        armar(*s);
        BitBlt(dc, 0, 0, s->an, s->al, s->armado, 0, 0, SRCCOPY);
        EndPaint(h, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(h, m, w, l);
    }
    InvalidateRect(h, nullptr, FALSE);
    return 0;
}

} // namespace

bool elegirZona(HINSTANCE inst, RECT& zona) {
    Seleccion s;
    s.x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s.y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s.an = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s.al = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    s.claro = copiaDe(nullptr, s.x, s.y, s.an, s.al);
    s.oscuro = copiaDe(s.claro, 0, 0, s.an, s.al);
    s.armado = copiaDe(s.claro, 0, 0, s.an, s.al);
    // Oscurecer: mezclar con un píxel negro al 55 %
    HDC negro = copiaDe(s.claro, 0, 0, 1, 1);
    SetPixel(negro, 0, 0, 0);
    AlphaBlend(s.oscuro, 0, 0, s.an, s.al, negro, 0, 0, 1, 1, {AC_SRC_OVER, 0, 140, 0});
    borrarCopia(negro);

    WNDCLASSW c = {};
    c.lpfnWndProc = procesar;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_CROSS);
    c.lpszClassName = L"EasyClipSelector";
    RegisterClassW(&c);
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, c.lpszClassName, L"Elegir parte de la pantalla", WS_POPUP,
                             s.x, s.y, s.an, s.al, nullptr, nullptr, inst, nullptr);
    if (h) {
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)&s);
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
        SetFocus(h);
        MSG m;
        while (!s.listo) {
            BOOL r = GetMessageW(&m, nullptr, 0, 0);
            if (r <= 0) { if (!r) PostQuitMessage(int(m.wParam)); break; }
            DispatchMessageW(&m);
        }
        DestroyWindow(h);
    }
    borrarCopia(s.claro);
    borrarCopia(s.oscuro);
    borrarCopia(s.armado);
    if (!s.aceptado) return false;
    zona = s.rect();
    zona.right -= (zona.right - zona.left) & 1;    // el video necesita medidas pares
    zona.bottom -= (zona.bottom - zona.top) & 1;
    OffsetRect(&zona, s.x, s.y);
    return true;
}

HWND crearMarco(HINSTANCE inst, const RECT& zona) {
    constexpr int G = 3;
    WNDCLASSW c = {};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = inst;
    c.hbrBackground = CreateSolidBrush(VERDE);
    c.lpszClassName = L"EasyClipMarco";
    if (!RegisterClassW(&c)) DeleteObject(c.hbrBackground);   // ya estaba registrada
    const RECT f = {zona.left - G, zona.top - G, zona.right + G, zona.bottom + G};
    const RECT franjas[] = {{f.left, f.top, f.right, zona.top}, {f.left, zona.bottom, f.right, f.bottom},
                            {f.left, zona.top, zona.left, zona.bottom}, {zona.right, zona.top, f.right, zona.bottom}};
    HWND primera = nullptr;   // dueña de las otras tres: al destruirla se van todas
    for (const RECT& r : franjas) {
        HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                                 c.lpszClassName, L"", WS_POPUP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                 primera, nullptr, inst, nullptr);
        if (!h) continue;
        SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
        ShowWindow(h, SW_SHOWNOACTIVATE);
        if (!primera) primera = h;
    }
    return primera;
}
