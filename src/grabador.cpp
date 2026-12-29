#include "grabador.h"
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "salida_audio.h"   // después de Media Foundation: sus encabezados chocan en el otro orden
#include <shlwapi.h>
#include <timeapi.h>
#include <cmath>

namespace {

constexpr int FPS = 30;
constexpr double HUECO_MAX = 0.25;          // s sin audio antes de rellenar con silencio
constexpr int ANCHO_MAX = 3840, ALTO_MAX = 2160;   // límite cómodo de los codificadores H.264
constexpr ULONGLONG LIMITE_FAT32 = 3900ull << 20;  // FAT32 no admite archivos de más de 4 GB
constexpr ULONGLONG DISCO_MINIMO = 200ull << 20;

double ahora() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

// Media Foundation se carga a mano: las ediciones N de Windows no la traen, y así se puede
// avisar en vez de que el programa ni siquiera abra.
struct MediaFoundation {
    decltype(&::MFStartup) Startup = nullptr;
    decltype(&::MFShutdown) Shutdown = nullptr;
    decltype(&::MFCreateFile) CreateFile_ = nullptr;
    decltype(&::MFCreateAttributes) CreateAttributes = nullptr;
    decltype(&::MFCreateMediaType) CreateMediaType = nullptr;
    decltype(&::MFCreateMemoryBuffer) CreateMemoryBuffer = nullptr;
    decltype(&::MFCreateSample) CreateSample = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) CreateSinkWriter = nullptr;
    bool lista = false;

    MediaFoundation() {
        HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !rw) return;
        auto tomar = [](HMODULE m, const char* n, auto& f) {
            f = reinterpret_cast<std::decay_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(m, n)));
            return f != nullptr;
        };
        lista = tomar(plat, "MFStartup", Startup) && tomar(plat, "MFShutdown", Shutdown)
            && tomar(plat, "MFCreateFile", CreateFile_) && tomar(plat, "MFCreateAttributes", CreateAttributes)
            && tomar(plat, "MFCreateMediaType", CreateMediaType) && tomar(plat, "MFCreateMemoryBuffer", CreateMemoryBuffer)
            && tomar(plat, "MFCreateSample", CreateSample) && tomar(rw, "MFCreateSinkWriterFromURL", CreateSinkWriter)
            && SUCCEEDED(Startup(MF_VERSION, MFSTARTUP_FULL));
    }
    ~MediaFoundation() { if (lista) Shutdown(); }
};

// ---------- Pantalla ----------

class Lienzo {   // imagen BGRA en memoria sobre la que GDI puede dibujar
public:
    ~Lienzo() {
        if (dc) { SelectObject(dc, viejo_); DeleteDC(dc); }
        if (bmp_) DeleteObject(bmp_);
    }
    bool crear(int an, int al) {
        BITMAPINFO b = {};
        b.bmiHeader.biSize = sizeof b.bmiHeader;
        b.bmiHeader.biWidth = an;
        b.bmiHeader.biHeight = -al;
        b.bmiHeader.biPlanes = 1;
        b.bmiHeader.biBitCount = 32;
        bmp_ = CreateDIBSection(nullptr, &b, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
        dc = CreateCompatibleDC(nullptr);
        if (!bmp_ || !dc) return false;
        viejo_ = SelectObject(dc, bmp_);
        return true;
    }
    HDC dc = nullptr;
    BYTE* px = nullptr;
private:
    HBITMAP bmp_ = nullptr;
    HGDIOBJ viejo_ = nullptr;
};

class Pantalla {
public:
    int ancho = 0, alto = 0;   // tamaño del video (siempre par)

    bool preparar(const RECT& z) {
        zona_ = z;
        an_ = (z.right - z.left) & ~1;
        al_ = (z.bottom - z.top) & ~1;
        double e = std::min({1.0, double(ANCHO_MAX) / an_, double(ALTO_MAX) / al_});
        ancho = int(an_ * e) & ~1;
        alto = int(al_ * e) & ~1;
        reducir_ = ancho != an_ || alto != al_;
        return completo_.crear(an_, al_) && (!reducir_ || reducido_.crear(ancho, alto));
    }

    // Deja en `nv12` (ancho * alto * 3 / 2 bytes) la imagen actual. Si Windows no permite
    // mirar (pantalla bloqueada, aviso de administrador), queda la última imagen.
    void capturar(BYTE* nv12) {
        HDC p = GetDC(nullptr);
        bool ok = BitBlt(completo_.dc, 0, 0, an_, al_, p, zona_.left, zona_.top, SRCCOPY | CAPTUREBLT);
        ReleaseDC(nullptr, p);
        if (ok) {
            dibujarCursor();
            if (reducir_) {
                SetStretchBltMode(reducido_.dc, HALFTONE);
                SetBrushOrgEx(reducido_.dc, 0, 0, nullptr);
                StretchBlt(reducido_.dc, 0, 0, ancho, alto, completo_.dc, 0, 0, an_, al_, SRCCOPY);
            }
        }
        GdiFlush();
        aNv12(reducir_ ? reducido_.px : completo_.px, nv12);
    }

    // Se usa la norma de color que los reproductores suponen para cada tamaño
    bool esHd() const { return ancho >= 1280 || alto > 576; }

private:
    void dibujarCursor() {
        CURSORINFO ci = {};
        ci.cbSize = sizeof ci;
        if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING)) return;
        ICONINFO ii;
        if (!GetIconInfo(ci.hCursor, &ii)) return;
        DrawIconEx(completo_.dc, ci.ptScreenPos.x - int(ii.xHotspot) - zona_.left,
                   ci.ptScreenPos.y - int(ii.yHotspot) - zona_.top, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
    }

    void aNv12(const BYTE* bgra, BYTE* nv12) const {
        // Coeficientes de R, G y B (x256) para Y, U y V en rango limitado: BT.709 y BT.601
        static const int C709[9] = {47, 157, 16, -26, -86, 112, 112, -102, -10};
        static const int C601[9] = {66, 129, 25, -38, -74, 112, 112, -94, -18};
        const int* c = esHd() ? C709 : C601;
        const int yr = c[0], yg = c[1], yb = c[2], ur = c[3], ug = c[4], ub = c[5], vr = c[6], vg = c[7], vb = c[8];
        const int an = ancho, paso = an * 4;
        for (int y = 0; y < alto; ++y) {
            const BYTE* __restrict o = bgra + size_t(y) * paso;
            BYTE* __restrict d = nv12 + size_t(y) * an;
            for (int x = 0; x < an; ++x)
                d[x] = BYTE(((yr * o[x * 4 + 2] + yg * o[x * 4 + 1] + yb * o[x * 4] + 128) >> 8) + 16);
        }
        for (int y = 0; y < alto / 2; ++y) {
            const BYTE* __restrict o = bgra + size_t(y) * 2 * paso;
            const BYTE* __restrict o2 = o + paso;
            BYTE* __restrict d = nv12 + size_t(an) * alto + size_t(y) * an;
            for (int x = 0; x < an / 2; ++x) {
                int b = o[x * 8] + o[x * 8 + 4] + o2[x * 8] + o2[x * 8 + 4];
                int g = o[x * 8 + 1] + o[x * 8 + 5] + o2[x * 8 + 1] + o2[x * 8 + 5];
                int r = o[x * 8 + 2] + o[x * 8 + 6] + o2[x * 8 + 2] + o2[x * 8 + 6];
                d[x * 2] = BYTE(((ur * r + ug * g + ub * b + 512) >> 10) + 128);
                d[x * 2 + 1] = BYTE(((vr * r + vg * g + vb * b + 512) >> 10) + 128);
            }
        }
    }

    RECT zona_ = {};
    int an_ = 0, al_ = 0;
    bool reducir_ = false;
    Lienzo completo_, reducido_;
};

// ---------- Archivo MP4 ----------

class Mp4 {
public:
    explicit Mp4(MediaFoundation& mf) : mf_(mf) {}
    ~Mp4() { cerrar(); }

    bool abrir(const std::wstring& archivo, const Pantalla& p, int hzAudio) {
        // La tarjeta de video ayuda en pantallas grandes; en las demás, el codificador de Windows
        // es más parejo entre equipos. Si una forma falla, se intenta la siguiente.
        bool grande = p.ancho * p.alto > 1920 * 1200;
        return (grande && intentar(archivo, p, hzAudio, true, true))
            || intentar(archivo, p, hzAudio, false, true)
            || intentar(archivo, p, hzAudio, false, false)
            || (!grande && intentar(archivo, p, hzAudio, true, true));
    }

    bool video(IMFMediaBuffer* b, LONGLONG cuadro, LONGLONG cuadros) {
        return escribir(flujoVideo_, b, cuadro * UN_SEGUNDO / FPS,
                        (cuadro + cuadros) * UN_SEGUNDO / FPS - cuadro * UN_SEGUNDO / FPS);
    }

    bool audio(const std::vector<float>& a, uint64_t desde, int hz) {
        size_t n = a.size() / 2;
        IMFMediaBuffer* b = nullptr;
        if (FAILED(mf_.CreateMemoryBuffer(DWORD(n * 4), &b))) return false;
        BYTE* d = nullptr;
        bool ok = SUCCEEDED(b->Lock(&d, nullptr, nullptr));
        if (ok) {
            auto* s = reinterpret_cast<int16_t*>(d);
            for (size_t i = 0; i < n * 2; ++i) s[i] = int16_t(std::lround(a[i] * 32767.f));
            b->Unlock();
            b->SetCurrentLength(DWORD(n * 4));
            LONGLONG t = LONGLONG(desde * UN_SEGUNDO / hz);
            ok = escribir(flujoAudio_, b, t, LONGLONG((desde + n) * UN_SEGUNDO / hz) - t);
        }
        b->Release();
        return ok;
    }

    // ¿El codificador va atrasado? Entonces se saltan imágenes para no llenar la memoria.
    bool atrasado(DWORD bytesPorCuadro) const {
        MF_SINK_WRITER_STATISTICS e = {};
        e.cb = sizeof e;
        return SUCCEEDED(escritor_->GetStatistics(flujoVideo_, &e)) && e.dwByteCountQueued > bytesPorCuadro * 12;
    }

    ULONGLONG tamano() const {
        QWORD n = 0;
        return SUCCEEDED(bytes_->GetLength(&n)) ? n : 0;
    }

    bool terminar() { return SUCCEEDED(escritor_->Finalize()); }

    void cerrar() {
        soltar(escritor_);
        if (bytes_) bytes_->Close();
        soltar(bytes_);
    }

private:
    bool escribir(DWORD flujo, IMFMediaBuffer* b, LONGLONG t, LONGLONG dur) {
        IMFSample* s = nullptr;
        if (FAILED(mf_.CreateSample(&s))) return false;
        bool ok = SUCCEEDED(s->AddBuffer(b)) && SUCCEEDED(s->SetSampleTime(t)) && SUCCEEDED(s->SetSampleDuration(dur))
            && SUCCEEDED(escritor_->WriteSample(flujo, s));
        s->Release();
        return ok;
    }

    IMFMediaType* tipoVideo(const Pantalla& p, const GUID& formato, bool detalles) {
        IMFMediaType* t = nullptr;
        if (FAILED(mf_.CreateMediaType(&t))) return nullptr;
        auto par = [](UINT32 a, UINT32 b) { return (UINT64(a) << 32) | b; };
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, formato);
        t->SetUINT64(MF_MT_FRAME_SIZE, par(UINT32(p.ancho), UINT32(p.alto)));
        t->SetUINT64(MF_MT_FRAME_RATE, par(FPS, 1));
        t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, par(1, 1));
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (detalles) {
            t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
            t->SetUINT32(MF_MT_YUV_MATRIX, p.esHd() ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601);
        }
        return t;
    }

    IMFMediaType* tipoAudio(const GUID& formato, int hz, UINT32 bytesPorSegundo) {
        IMFMediaType* t = nullptr;
        if (FAILED(mf_.CreateMediaType(&t))) return nullptr;
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        t->SetGUID(MF_MT_SUBTYPE, formato);
        t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(hz));
        t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPorSegundo);
        return t;
    }

    bool agregar(IMFMediaType* salida, IMFMediaType* entrada, DWORD* flujo) {
        bool ok = salida && entrada && SUCCEEDED(escritor_->AddStream(salida, flujo))
            && SUCCEEDED(escritor_->SetInputMediaType(*flujo, entrada, nullptr));
        soltar(salida);
        soltar(entrada);
        return ok;
    }

    bool intentar(const std::wstring& archivo, const Pantalla& p, int hz, bool tarjeta, bool detalles) {
        cerrar();
        if (FAILED(mf_.CreateFile_(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, archivo.c_str(), &bytes_)))
            return false;
        IMFAttributes* a = nullptr;
        if (FAILED(mf_.CreateAttributes(&a, 3))) return false;
        a->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
        a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, tarjeta);
        a->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);   // el atraso lo controla atrasado()
        HRESULT hr = mf_.CreateSinkWriter(nullptr, bytes_, a, &escritor_);
        a->Release();
        if (FAILED(hr)) return false;

        IMFMediaType* h264 = tipoVideo(p, MFVideoFormat_H264, detalles);
        if (!h264) return false;
        // Unos 7,5 Mbps en Full HD: el texto se lee nítido
        h264->SetUINT32(MF_MT_AVG_BITRATE, UINT32(std::clamp(double(p.ancho) * p.alto * FPS * 0.12, 1.5e6, 30e6)));
        if (detalles) h264->SetUINT32(MF_MT_MPEG2_PROFILE, 100);   // perfil High
        if (!agregar(h264, tipoVideo(p, MFVideoFormat_NV12, detalles), &flujoVideo_)) return false;

        if (hz) {
            IMFMediaType* pcm = tipoAudio(MFAudioFormat_PCM, hz, UINT32(hz) * 4);
            if (pcm) pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            if (!agregar(tipoAudio(MFAudioFormat_AAC, hz, 24000), pcm, &flujoAudio_)) return false;
        }
        return SUCCEEDED(escritor_->BeginWriting());
    }

    MediaFoundation& mf_;
    IMFByteStream* bytes_ = nullptr;
    IMFSinkWriter* escritor_ = nullptr;
    DWORD flujoVideo_ = 0, flujoAudio_ = 0;
};

// ---------- Audio ----------

// AAC solo admite 44,1 y 48 kHz. Los múltiplos (96, 192...) se promedian; el resto se interpola.
class Remuestreador {
public:
    void aplicar(std::vector<float>& a, int de, int hasta) {
        if (de == hasta || a.empty()) return;
        std::vector<float> r;
        if (de % hasta == 0) {
            const int k = de / hasta;
            for (size_t i = 0; i + 1 < a.size(); i += 2) {
                suma_[0] += a[i];
                suma_[1] += a[i + 1];
                if (++juntos_ >= k) {
                    for (float& s : suma_) { r.push_back(s / float(juntos_)); s = 0; }
                    juntos_ = 0;
                }
            }
        } else {
            const double n = double(a.size() / 2), paso = double(de) / hasta;
            auto en = [&](long i, int c) { return i < 0 ? previo_[c] : a[size_t(i) * 2 + size_t(c)]; };
            // pos_ se mide desde el último cuadro del bloque anterior (índice -1)
            for (; pos_ < n; pos_ += paso) {
                long i = long(std::floor(pos_)) - 1;
                float t = float(pos_ - std::floor(pos_));
                for (int c = 0; c < 2; ++c) r.push_back(en(i, c) * (1 - t) + en(i + 1, c) * t);
            }
            pos_ -= n;
            previo_[0] = a[a.size() - 2];
            previo_[1] = a[a.size() - 1];
        }
        a.swap(r);
    }
private:
    double pos_ = 0;
    int juntos_ = 0;
    float suma_[2] = {0, 0}, previo_[2] = {0, 0};
};

struct Disco {
    std::wstring carpeta;
    bool fat32 = false;

    explicit Disco(const std::wstring& archivo) : carpeta(archivo.substr(0, archivo.find_last_of(L'\\') + 1)) {
        wchar_t raiz[MAX_PATH] = L"", tipo[32] = L"";
        if (GetVolumePathNameW(archivo.c_str(), raiz, MAX_PATH)
            && GetVolumeInformationW(raiz, nullptr, 0, nullptr, nullptr, nullptr, tipo, 32))
            fat32 = !_wcsnicmp(tipo, L"FAT", 3);
    }
    bool casiLleno() const {
        ULARGE_INTEGER libre;
        return GetDiskFreeSpaceExW(carpeta.c_str(), &libre, nullptr, nullptr) && libre.QuadPart < DISCO_MINIMO;
    }
};

} // namespace

void Grabador::iniciar(const Pedido& p) {
    esperar();
    parar_ = false;
    pausado_ = false;
    segundos_ = 0;
    aviso_.clear();
    guardado_ = false;
    hilo_ = std::thread(&Grabador::trabajar, this, p);
}

void Grabador::trabajar(Pedido p) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Que ni el PC ni la pantalla se apaguen en medio de una grabación
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    timeBeginPeriod(1);
    aviso_ = grabar(p);
    if (!guardado_) DeleteFileW(p.archivo.c_str());   // no dejar un video vacío o inservible
    timeEndPeriod(1);
    SetThreadExecutionState(ES_CONTINUOUS);
    CoUninitialize();
    PostMessageW(ventana_, mensaje_, 0, 0);
}

std::wstring Grabador::grabar(const Pedido& pedido) {
    MediaFoundation mf;
    if (!mf.lista)
        return L"A este Windows le faltan los componentes de video. Si es una edición N, instala "
               L"\"Paquete de características multimedia\" desde Configuración > Características opcionales.";
    Disco disco(pedido.archivo);
    if (disco.casiLleno()) return L"Queda muy poco espacio en el disco. Libera espacio o elige otra carpeta.";

    IMMDeviceEnumerator* enumerador = nullptr;
    struct Soltar { IMMDeviceEnumerator*& e; ~Soltar() { soltar(e); } } soltarAlFinal{enumerador};
    if (pedido.sonido && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                                 __uuidof(IMMDeviceEnumerator), (void**)&enumerador)))
        return L"Windows no permitió acceder al audio. Puedes grabar con la opción Sin sonido.";
    Salida salida(enumerador);
    if (pedido.sonido && !salida.abrir())
        return L"No encontré una salida de audio. Conecta parlantes o audífonos, o graba con la opción Sin sonido.";
    const int hz = !pedido.sonido ? 0 : salida.hz() % 44100 == 0 ? 44100 : 48000;

    Pantalla pantalla;
    if (!pantalla.preparar(pedido.zona)) return L"No hay memoria suficiente para grabar una zona tan grande.";
    const DWORD bytesCuadro = DWORD(pantalla.ancho) * DWORD(pantalla.alto) * 3 / 2;

    Mp4 mp4(mf);
    if (!mp4.abrir(pedido.archivo, pantalla, hz)) {
        mp4.cerrar();
        bool creado = PathFileExistsW(pedido.archivo.c_str());
        return creado ? L"Windows no pudo preparar el video MP4 en este equipo."
                      : L"No pude crear el archivo. Elige otra carpeta para guardar.";
    }

    std::vector<float> audio;
    Remuestreador remuestreador;
    uint64_t cuadrosAudio = 0;
    std::wstring aviso;
    bool ok = true;

    // Cada imagen se escribe cuando llega la siguiente, porque recién ahí se sabe cuánto duró
    IMFMediaBuffer* pendiente = nullptr;
    LONGLONG nPendiente = 0;
    auto capturar = [&](LONGLONG n) {
        IMFMediaBuffer* b = nullptr;
        BYTE* d = nullptr;
        if (FAILED(mf.CreateMemoryBuffer(bytesCuadro, &b))) return false;
        if (FAILED(b->Lock(&d, nullptr, nullptr))) { b->Release(); return false; }
        pantalla.capturar(d);
        b->Unlock();
        b->SetCurrentLength(bytesCuadro);
        bool bien = !pendiente || mp4.video(pendiente, nPendiente, n - nPendiente);
        soltar(pendiente);
        pendiente = b;
        nPendiente = n;
        return bien;
    };

    Sleep(250);   // la ventana termina de achicarse antes de la primera imagen
    if (pedido.sonido) { salida.leer(audio); audio.clear(); }

    double t0 = ahora(), ultimoDato = t0, ultimaRevision = t0, pausaDesde = 0;
    double desfase = 0;   // cuánto se corrió el reloj del audio respecto al del PC
    LONGLONG n = 0;
    ok = capturar(0);
    while (ok && !parar_) {
        double reloj = ahora();
        audio.clear();
        if (pedido.sonido && salida.abierta() && !salida.leer(audio)) salida.cerrar();

        if (pausado_) {
            if (!pausaDesde) pausaDesde = reloj;
            Sleep(15);
            continue;
        }
        if (pausaDesde) {
            t0 += reloj - pausaDesde;
            pausaDesde = 0;
            ultimoDato = reloj;
            audio.clear();
        }
        const double t = reloj - t0;

        if (pedido.sonido) {
            if (!audio.empty()) {
                remuestreador.aplicar(audio, salida.hz(), hz);
                ultimoDato = reloj;
            } else if (reloj - ultimoDato > HUECO_MAX) {
                audio.assign(size_t((reloj - ultimoDato) * hz) * 2, 0.f);
                ultimoDato = reloj;
            }
            if (!audio.empty()) {
                ok = mp4.audio(audio, cuadrosAudio, hz);
                cuadrosAudio += audio.size() / 2;
                // El video sigue de a poco al reloj del audio: en grabaciones largas no se desincronizan
                desfase += 0.005 * (t - double(cuadrosAudio) / hz - 0.02 - desfase);
            }
        }

        const double tv = t - desfase;
        n = std::max(n, LONGLONG(tv * FPS));
        segundos_ = t;
        // Aunque el codificador siga atrasado, al menos una imagen por segundo
        if (ok && n > nPendiente && (n - nPendiente >= FPS || !mp4.atrasado(bytesCuadro))) ok = capturar(n);

        if (reloj - ultimaRevision > 1) {
            ultimaRevision = reloj;
            if (pedido.sonido && (!salida.abierta() || salida.cambioPredeterminada())) salida.abrir();
            if (disco.casiLleno()) {
                aviso = L"El disco está casi lleno, así que detuve la grabación. Lo grabado quedó guardado.";
                break;
            }
            if (disco.fat32 && mp4.tamano() > LIMITE_FAT32) {
                aviso = L"El video llegó a 4 GB, el máximo que admite este disco (FAT32). Lo grabado quedó guardado.";
                break;
            }
        }
        double falta = double(n + 1) / FPS - (ahora() - t0 - desfase);
        if (falta > 0) Sleep(DWORD(std::clamp(falta * 1000, 1.0, 15.0)));
    }

    if (pendiente) ok = mp4.video(pendiente, nPendiente, std::max<LONGLONG>(1, n + 1 - nPendiente)) && ok;
    soltar(pendiente);
    bool cerrado = mp4.terminar();
    mp4.cerrar();
    if (!cerrado) return L"No se pudo terminar el video, y no quedó guardado. Revisa el espacio en disco e intenta de nuevo.";
    guardado_ = true;
    if (!ok) return L"La grabación se interrumpió por un problema al escribir el video. Se guardó lo grabado hasta ahí.";
    return aviso;
}
