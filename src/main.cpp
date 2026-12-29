// Easy Clip: ventana principal.
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
using std::min; using std::max;
#include <gdiplus.h>
#include "grabador.h"
#include "recursos.h"
#include "selector.h"

namespace gp = Gdiplus;

namespace {

constexpr UINT WM_FIN_GRABACION = WM_APP + 1;
constexpr int ANCHO = 400, ALTO = 484;           // tamaño interior a 96 ppp
constexpr int BARRA_ANCHO = 372, BARRA_ALTO = 60;  // barra flotante mientras graba
constexpr DWORD ESTILO = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr DWORD ESTILO_BARRA = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr DWORD NO_CAPTURAR = 0x11;              // WDA_EXCLUDEFROMCAPTURE (Windows 10 2004 en adelante)

enum { ID_GRABAR = 100, ID_PAUSA, ID_DETENER, ID_COMPLETA, ID_PARTE, ID_CON_SONIDO, ID_SIN_SONIDO, ID_CAMBIAR, ID_ABRIR };
enum { TECLA_DETENER = 1, TECLA_PAUSA };
enum class Estado { Listo, Grabando, Pausado, Guardando };

const gp::Color VERDE(0xFF0F7F45), VERDE_OSCURO(0xFF0A5530), VERDE_SUAVE(0xFFE2F4EA), VERDE_MEDIO(0xFFAFDDC3),
    BLANCO(0xFFFFFFFF), GRIS(0xFF4F6358);

HWND g_ventana, g_grabar, g_pausa, g_detener, g_completa, g_parte, g_conSonido, g_sinSonido, g_cambiar, g_abrir, g_marco;
std::unique_ptr<Grabador> g_grabador;
std::unique_ptr<gp::Bitmap> g_logo;
Estado g_estado = Estado::Listo;
bool g_cerrarAlTerminar = false;
int g_dpi = 96;
bool g_soloParte = false, g_sonido = true, g_barra = false;
RECT g_zona = {}, g_lugar = {};   // parte elegida; posición de la ventana completa
std::wstring g_carpetaExe, g_carpetaPredet, g_carpeta, g_archivo, g_ultimo, g_mensaje;

int S(int v) { return MulDiv(v, g_dpi, 96); }
bool ocupado() { return g_estado != Estado::Listo; }
bool activo() { return g_estado == Estado::Grabando || g_estado == Estado::Pausado; }

// ---------- Carpetas y preferencias (EasyClip.ini, junto al .exe) ----------

std::wstring rutaIni() { return g_carpetaExe + L"\\EasyClip.ini"; }

void guardarIni(const wchar_t* clave, const std::wstring& valor) {
    // Con BOM UTF-16, para que las rutas con tildes o eñes se conserven
    HANDLE h = CreateFileW(rutaIni().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD n;
        WriteFile(h, L"\xFEFF", 2, &n, nullptr);
        CloseHandle(h);
    }
    WritePrivateProfileStringW(L"EasyClip", clave, valor.empty() ? nullptr : valor.c_str(), rutaIni().c_str());
}

std::wstring leerIni(const wchar_t* clave) {
    wchar_t b[1024];
    GetPrivateProfileStringW(L"EasyClip", clave, L"", b, 1024, rutaIni().c_str());
    return b;
}

bool sePuedeEscribir(const std::wstring& carpeta) {
    std::wstring p = carpeta + L"\\~easyclip.tmp";
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

void prepararCarpetas() {
    wchar_t b[32768];
    GetModuleFileNameW(nullptr, b, 32768);
    PathRemoveFileSpecW(b);
    PathRemoveBackslashW(b);
    g_carpetaExe = b;
    if (sePuedeEscribir(g_carpetaExe)) {
        g_carpetaPredet = g_carpetaExe + L"\\Grabaciones";
    } else {
        PWSTR videos = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &videos))) g_carpetaPredet = std::wstring(videos) + L"\\Easy Clip";
        else g_carpetaPredet = g_carpetaExe;
        CoTaskMemFree(videos);
    }
    g_carpeta = leerIni(L"Carpeta");
    if (g_carpeta.empty() || !PathIsDirectoryW(g_carpeta.c_str())) g_carpeta = g_carpetaPredet;
}

std::wstring nombreNuevo() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t n[80];
    swprintf(n, 80, L"\\EasyClip %04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring base = g_carpeta + n, p = base + L".mp4";
    for (int i = 2; PathFileExistsW(p.c_str()); ++i) p = base + L" (" + std::to_wstring(i) + L").mp4";
    return p;
}

// ---------- Estado ----------

RECT pantallaActual() {   // la pantalla donde está la ventana
    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(g_ventana, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

std::wstring medidas(const RECT& r) {
    return std::to_wstring(r.right - r.left) + L" × " + std::to_wstring(r.bottom - r.top);
}

void actualizar() {
    SetWindowTextW(g_grabar, g_estado == Estado::Guardando ? L"Guardando…" : L"Grabar");
    SetWindowTextW(g_pausa, g_estado == Estado::Pausado ? L"Continuar" : L"Pausar");
    for (HWND b : {g_grabar, g_completa, g_parte, g_conSonido, g_sinSonido, g_cambiar}) EnableWindow(b, !ocupado());
    for (HWND b : {g_grabar, g_completa, g_parte, g_conSonido, g_sinSonido, g_cambiar, g_abrir}) ShowWindow(b, g_barra ? SW_HIDE : SW_SHOWNA);
    for (HWND b : {g_pausa, g_detener}) ShowWindow(b, g_barra ? SW_SHOWNA : SW_HIDE);
    SetWindowTextW(g_ventana, g_estado == Estado::Grabando ? L"● Grabando - Easy Clip"
                              : g_estado == Estado::Pausado ? L"En pausa - Easy Clip" : L"Easy Clip");
    if (activo()) SetTimer(g_ventana, 1, 200, nullptr); else KillTimer(g_ventana, 1);
    RedrawWindow(g_ventana, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

// Mientras graba, la ventana se reduce a una barra que no aparece en el video
void aBarra(const RECT& zona) {
    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(g_ventana, MONITOR_DEFAULTTONEAREST), &mi);
    GetWindowRect(g_ventana, &g_lugar);
    g_barra = true;
    bool oculta = SetWindowDisplayAffinity(g_ventana, NO_CAPTURAR);
    SetWindowLongPtrW(g_ventana, GWL_STYLE, ESTILO_BARRA | WS_VISIBLE);
    RECT r = {0, 0, S(BARRA_ANCHO), S(BARRA_ALTO)};
    OffsetRect(&r, mi.rcWork.right - r.right - S(16), mi.rcWork.bottom - r.bottom - S(16));
    SetWindowPos(g_ventana, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
    RECT cruce;
    // En Windows más antiguos no se puede ocultar del video: se minimiza si estorba
    if (!oculta && IntersectRect(&cruce, &r, &zona)) ShowWindow(g_ventana, SW_MINIMIZE);
}

void aVentana() {
    if (!g_barra) return;
    g_barra = false;
    if (IsIconic(g_ventana)) ShowWindow(g_ventana, SW_RESTORE);
    SetWindowLongPtrW(g_ventana, GWL_STYLE, ESTILO | WS_VISIBLE);
    SetWindowPos(g_ventana, HWND_NOTOPMOST, g_lugar.left, g_lugar.top, g_lugar.right - g_lugar.left, g_lugar.bottom - g_lugar.top, SWP_FRAMECHANGED);
    SetWindowDisplayAffinity(g_ventana, 0);
}

void elegirParte() {
    ShowWindow(g_ventana, SW_HIDE);
    Sleep(250);   // que la ventana alcance a desaparecer de la imagen
    RECT z;
    if (elegirZona(GetModuleHandleW(nullptr), z)) {
        g_zona = z;
        g_soloParte = true;
    }
    ShowWindow(g_ventana, SW_SHOW);
    SetForegroundWindow(g_ventana);
    actualizar();
    SetFocus(g_soloParte ? g_grabar : g_parte);
}

void empezar() {
    RECT zona = pantallaActual();
    if (g_soloParte) {
        // Si se desconectó una pantalla, la parte elegida puede ya no existir
        RECT todo = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0}, cruce;
        todo.right = todo.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        todo.bottom = todo.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (!IntersectRect(&cruce, &g_zona, &todo) || !EqualRect(&cruce, &g_zona)) { elegirParte(); return; }
        zona = g_zona;
    }
    SHCreateDirectoryExW(nullptr, g_carpeta.c_str(), nullptr);
    g_archivo = nombreNuevo();
    g_mensaje.clear();
    g_estado = Estado::Grabando;
    aBarra(zona);
    if (g_soloParte) g_marco = crearMarco(GetModuleHandleW(nullptr), zona);
    actualizar();
    SetFocus(g_detener);
    RegisterHotKey(g_ventana, TECLA_DETENER, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F9);
    RegisterHotKey(g_ventana, TECLA_PAUSA, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F10);
    g_grabador->iniciar({g_archivo, zona, g_sonido});
}

void pausar() {
    if (!activo()) return;
    g_estado = g_estado == Estado::Pausado ? Estado::Grabando : Estado::Pausado;
    g_grabador->pausar(g_estado == Estado::Pausado);
    actualizar();
}

void salirDeBarra() {
    UnregisterHotKey(g_ventana, TECLA_DETENER);
    UnregisterHotKey(g_ventana, TECLA_PAUSA);
    if (g_marco) { DestroyWindow(g_marco); g_marco = nullptr; }
    aVentana();
}

void detener() {
    if (!activo()) return;
    g_grabador->detener();
    g_estado = Estado::Guardando;
    salirDeBarra();
    actualizar();
}

void alTerminar() {
    g_grabador->esperar();
    std::wstring aviso = g_grabador->aviso();
    salirDeBarra();
    g_estado = Estado::Listo;
    if (g_grabador->guardado()) {
        g_ultimo = g_archivo;
        g_mensaje = std::wstring(L"Guardado: ") + PathFindFileNameW(g_archivo.c_str());
    }
    actualizar();
    if (GetForegroundWindow() == g_ventana) SetFocus(g_grabar);   // al desactivarse el botón se pierde el foco
    if (!aviso.empty()) MessageBoxW(g_ventana, aviso.c_str(), L"Easy Clip", MB_ICONWARNING);
    if (g_cerrarAlTerminar) DestroyWindow(g_ventana);
}

void elegirCarpeta() {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    d->SetTitle(L"¿Dónde guardo los videos?");
    IShellItem* it = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(g_carpeta.c_str(), nullptr, IID_PPV_ARGS(&it)))) {
        d->SetFolder(it);
        it->Release();
    }
    if (SUCCEEDED(d->Show(g_ventana)) && SUCCEEDED(d->GetResult(&it))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            if (sePuedeEscribir(p)) {
                g_carpeta = p;
                PathRemoveBackslashW(&g_carpeta[0]);
                g_carpeta.resize(wcslen(g_carpeta.c_str()));
                // La carpeta predeterminada no se anota: así funciona aunque cambie la letra del pendrive
                guardarIni(L"Carpeta", g_carpeta == g_carpetaPredet ? L"" : g_carpeta);
            } else {
                MessageBoxW(g_ventana, L"No tengo permiso para guardar en esa carpeta. Elige otra.", L"Easy Clip", MB_ICONWARNING);
            }
            CoTaskMemFree(p);
        }
        it->Release();
    }
    d->Release();
    InvalidateRect(g_ventana, nullptr, FALSE);
}

void abrirCarpeta() {
    // Si hay una grabación recién hecha, se abre la carpeta con ella seleccionada
    if (!g_ultimo.empty() && PathFileExistsW(g_ultimo.c_str())) {
        if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(g_ultimo.c_str())) {
            HRESULT hr = SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
            ILFree(id);
            if (SUCCEEDED(hr)) return;
        }
    }
    SHCreateDirectoryExW(nullptr, g_carpeta.c_str(), nullptr);
    ShellExecuteW(g_ventana, L"open", g_carpeta.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---------- Dibujo ----------

void redondeado(gp::GraphicsPath& p, gp::RectF r, float radio) {
    float d = min(radio * 2, min(r.Width, r.Height));
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

void rellenar(gp::Graphics& g, gp::RectF r, float radio, gp::Color c) {
    gp::GraphicsPath p;
    redondeado(p, r, radio);
    gp::SolidBrush b(c);
    g.FillPath(&b, &p);
}

void texto(HDC dc, const std::wstring& t, RECT r, int px, int peso, gp::Color c, UINT formato) {
    HFONT f = CreateFontW(-S(px), 0, 0, 0, peso, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ viejo = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c.ToCOLORREF());
    DrawTextW(dc, t.c_str(), -1, &r, formato | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, viejo);
    DeleteObject(f);
}

RECT caja(int x, int y, int an, int al) { return {S(x), S(y), S(x + an), S(y + al)}; }

std::wstring reloj() {
    int s = int(g_grabador->segundos());
    wchar_t t[32];
    swprintf(t, 32, L"%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    return t;
}

void pintar(HDC dc, RECT rc) {
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush blanco(BLANCO), verde(VERDE);
        g.FillRectangle(&verde, 0, 0, int(rc.right), int(rc.bottom));
        if (g_barra) {
            // Punto lleno: grabando. Solo el contorno: en pausa
            gp::RectF p(float(S(16)), float(S(24)), float(S(12)), float(S(12)));
            gp::Pen lapiz(BLANCO, float(S(2)));
            if (g_estado == Estado::Pausado) g.DrawEllipse(&lapiz, p); else g.FillEllipse(&blanco, p);
        } else {
            g.FillRectangle(&blanco, 0, S(80), int(rc.right), int(rc.bottom));
            if (g_logo) g.DrawImage(g_logo.get(), S(20), S(12), S(56), S(56));
        }
    }
    if (g_barra) {
        texto(dc, reloj(), caja(38, 10, 104, 40), 22, FW_SEMIBOLD, BLANCO, DT_LEFT);
        return;
    }
    texto(dc, L"Easy Clip", caja(90, 14, 290, 30), 22, FW_SEMIBOLD, BLANCO, DT_LEFT);
    texto(dc, L"Graba en MP4 lo que pasa en tu pantalla", caja(90, 43, 290, 22), 14, FW_NORMAL, BLANCO, DT_LEFT);
    texto(dc, reloj(), caja(0, 92, ANCHO, 64), 48, FW_SEMIBOLD, VERDE_OSCURO, DT_CENTER);

    texto(dc, L"Pantalla", caja(24, 168, 80, 36), 14, FW_NORMAL, GRIS, DT_LEFT);
    texto(dc, L"Sonido", caja(24, 234, 80, 36), 14, FW_NORMAL, GRIS, DT_LEFT);
    std::wstring detalle = g_soloParte ? L"Parte de " + medidas(g_zona) + L". Presiona para cambiar"
        : GetSystemMetrics(SM_CMONITORS) > 1 ? L"Donde está esta ventana: " + medidas(pantallaActual())
        : medidas(pantallaActual());
    texto(dc, detalle, caja(110, 206, 266, 22), 13, FW_NORMAL, GRIS, DT_LEFT | DT_END_ELLIPSIS);

    texto(dc, L"Guardar en", caja(24, 352, 80, 30), 14, FW_NORMAL, GRIS, DT_LEFT);
    texto(dc, g_carpeta, caja(108, 352, 176, 30), 14, FW_NORMAL, VERDE_OSCURO, DT_LEFT | DT_PATH_ELLIPSIS);

    std::wstring m = g_estado == Estado::Guardando ? L"Guardando…"
                   : g_mensaje.empty() ? L"Para detener: botón o Ctrl + Shift + F9" : g_mensaje;
    texto(dc, m, caja(16, 442, ANCHO - 32, 28), 14, FW_NORMAL, GRIS, DT_CENTER | DT_END_ELLIPSIS);
}

void pintarBoton(const DRAWITEMSTRUCT* d) {
    int an = d->rcItem.right, al = d->rcItem.bottom;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, an, al);
    HGDIOBJ viejo = SelectObject(mem, bmp);
    const int id = int(d->CtlID);
    bool elegido = (id == ID_COMPLETA && !g_soloParte) || (id == ID_PARTE && g_soloParte)
        || (id == ID_CON_SONIDO && g_sonido) || (id == ID_SIN_SONIDO && !g_sonido);
    bool principal = id == ID_GRABAR || elegido, apagado = d->itemState & ODS_DISABLED, hundido = d->itemState & ODS_SELECTED;
    gp::Color fondo = apagado ? VERDE_SUAVE : principal ? (hundido ? VERDE_OSCURO : VERDE) : (hundido ? VERDE_MEDIO : VERDE_SUAVE);
    gp::Color letra = apagado ? gp::Color(0xFF7A9C89) : principal ? BLANCO : VERDE_OSCURO;
    wchar_t t[64];
    GetWindowTextW(d->hwndItem, t, 64);
    {
        gp::Graphics g(mem);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.Clear(g_barra ? VERDE : BLANCO);
        gp::RectF r(1.f, 1.f, an - 3.f, al - 3.f);
        rellenar(g, r, float(S(id == ID_GRABAR ? 12 : 8)), fondo);
        if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
            gp::GraphicsPath p;
            r.Inflate(-float(S(3)), -float(S(3)));
            redondeado(p, r, float(S(id == ID_GRABAR ? 9 : 5)));
            gp::Pen lapiz(principal ? BLANCO : VERDE, float(S(2)));
            g.DrawPath(&lapiz, &p);
        }
    }
    RECT r = {0, 0, an, al};
    texto(mem, t, r, id == ID_GRABAR ? 17 : 14, FW_SEMIBOLD, letra, DT_CENTER);
    BitBlt(d->hDC, 0, 0, an, al, mem, 0, 0, SRCCOPY);
    SelectObject(mem, viejo);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void acomodar() {
    auto poner = [](HWND h, int x, int y, int an, int al) { MoveWindow(h, S(x), S(y), S(an), S(al), TRUE); };
    poner(g_completa, 108, 168, 148, 36);
    poner(g_parte, 262, 168, 114, 36);
    poner(g_conSonido, 108, 234, 148, 36);
    poner(g_sinSonido, 262, 234, 114, 36);
    poner(g_grabar, 24, 288, 352, 48);
    poner(g_cambiar, 292, 352, 84, 30);
    poner(g_abrir, 24, 396, 352, 36);
    poner(g_pausa, 150, 12, 100, 36);
    poner(g_detener, 258, 12, 100, 36);
}

std::unique_ptr<gp::Bitmap> cargarPng(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return nullptr;
    IStream* s = SHCreateMemStream((const BYTE*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r));
    std::unique_ptr<gp::Bitmap> b(gp::Bitmap::FromStream(s));
    s->Release();
    return b;
}

// ---------- Ventana ----------

LRESULT CALLBACK procesar(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_ventana = h;
        g_grabador = std::make_unique<Grabador>(h, WM_FIN_GRABACION);
        auto crear = [h](const wchar_t* t, int id) {
            return CreateWindowW(L"BUTTON", t, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, h, (HMENU)(INT_PTR)id, nullptr, nullptr);
        };
        // El orden de creación es el orden al avanzar con Tab
        g_completa = crear(L"Pantalla completa", ID_COMPLETA);
        g_parte = crear(L"Una parte", ID_PARTE);
        g_conSonido = crear(L"Con sonido", ID_CON_SONIDO);
        g_sinSonido = crear(L"Sin sonido", ID_SIN_SONIDO);
        g_grabar = crear(L"Grabar", ID_GRABAR);
        g_cambiar = crear(L"Cambiar", ID_CAMBIAR);
        g_abrir = crear(L"Abrir carpeta", ID_ABRIR);
        g_pausa = crear(L"Pausar", ID_PAUSA);
        g_detener = crear(L"Detener", ID_DETENER);
        g_sonido = leerIni(L"Sonido") != L"0";
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_GRABAR: if (!ocupado()) empezar(); return 0;
        case ID_DETENER: detener(); return 0;
        case ID_PAUSA: pausar(); return 0;
        case ID_COMPLETA: g_soloParte = false; actualizar(); return 0;
        case ID_PARTE: elegirParte(); return 0;
        case ID_CON_SONIDO:
        case ID_SIN_SONIDO:
            g_sonido = LOWORD(w) == ID_CON_SONIDO;
            guardarIni(L"Sonido", g_sonido ? L"1" : L"0");
            actualizar();
            return 0;
        case ID_CAMBIAR: elegirCarpeta(); return 0;
        case ID_ABRIR: abrirCarpeta(); return 0;
        }
        break;
    case WM_TIMER: {
        RECT r = caja(0, 0, 148, BARRA_ALTO);
        InvalidateRect(h, &r, FALSE);
        return 0;
    }
    case WM_HOTKEY:
        if (w == TECLA_DETENER) detener(); else pausar();
        return 0;
    case WM_NCHITTEST:   // la barra se arrastra desde cualquier parte
        if (g_barra) return HTCAPTION;
        break;
    case WM_MOVE:
    case WM_DISPLAYCHANGE:
        if (!g_barra) InvalidateRect(h, nullptr, FALSE);   // la medida depende de la pantalla en que está
        break;
    case WM_FIN_GRABACION:
        alTerminar();
        return 0;
    case WM_DRAWITEM:
        pintarBoton((const DRAWITEMSTRUCT*)l);
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(h, &ps);
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ viejo = SelectObject(mem, bmp);
        pintar(mem, rc);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, viejo);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(w);
        auto* r = (const RECT*)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        acomodar();
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    case WM_CLOSE:
        // Cerrar mientras graba no pierde nada: primero termina el MP3
        if (ocupado()) {
            g_cerrarAlTerminar = true;
            detener();
            return 0;
        }
        break;
    case WM_ENDSESSION:
        if (w && ocupado()) { g_grabador->detener(); g_grabador->esperar(); }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int mostrar) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    gp::GdiplusStartupInput entrada;
    ULONG_PTR ficha;
    gp::GdiplusStartup(&ficha, &entrada, nullptr);
    prepararCarpetas();
    g_logo = cargarPng(IDR_LOGO);

    WNDCLASSEXW c = {};
    c.cbSize = sizeof c;
    c.lpfnWndProc = procesar;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    c.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    c.lpszClassName = L"EasyClip";
    RegisterClassExW(&c);

    HWND h = CreateWindowExW(0, L"EasyClip", L"Easy Clip", ESTILO, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, inst, nullptr);
    if (!h) return 1;

    // GetDpiForWindow existe desde Windows 10 1607
    HMODULE u = GetModuleHandleW(L"user32.dll");
    auto dpiDe = (UINT(WINAPI*)(HWND))(void*)GetProcAddress(u, "GetDpiForWindow");
    auto ajustar = (BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT))(void*)GetProcAddress(u, "AdjustWindowRectExForDpi");
    if (dpiDe) g_dpi = int(dpiDe(h));
    RECT r = {0, 0, S(ANCHO), S(ALTO)};
    if (ajustar) ajustar(&r, ESTILO, FALSE, 0, UINT(g_dpi)); else AdjustWindowRect(&r, ESTILO, FALSE);
    SetWindowPos(h, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    acomodar();
    actualizar();
    ShowWindow(h, mostrar);
    SetFocus(g_grabar);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(h, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_grabador.reset();
    g_logo.reset();
    gp::GdiplusShutdown(ficha);
    CoUninitialize();
    return 0;
}
