// Captura de lo que suena en el PC (WASAPI loopback). Mismo código que Easy Cap.
#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

template <class T> void soltar(T*& p) { if (p) { p->Release(); p = nullptr; } }

constexpr REFERENCE_TIME UN_SEGUNDO = 10000000;

// La salida de audio predeterminada, abierta en modo loopback.
class Salida {
public:
    explicit Salida(IMMDeviceEnumerator* e) : enumerador_(e) {}
    ~Salida() { cerrar(); }

    bool abierta() const { return captura_ != nullptr; }
    int hz() const { return hz_; }

    bool abrir() {
        cerrar();
        IMMDevice* disp = nullptr;
        if (FAILED(enumerador_->GetDefaultAudioEndpoint(eRender, eConsole, &disp))) return false;
        bool ok = abrir(disp);
        disp->Release();
        if (!ok) cerrar();
        return ok;
    }

    // ¿El usuario cambió de parlantes a audífonos (u otra salida)?
    bool cambioPredeterminada() {
        IMMDevice* disp = nullptr;
        if (FAILED(enumerador_->GetDefaultAudioEndpoint(eRender, eConsole, &disp))) return false;
        bool cambio = idDe(disp) != id_;
        disp->Release();
        return cambio;
    }

    // Agrega a `sal` (estéreo intercalado) todo lo disponible. false = se perdió el dispositivo.
    bool leer(std::vector<float>& sal) {
        alimentarSilencio();
        for (;;) {
            UINT32 n = 0;
            if (FAILED(captura_->GetNextPacketSize(&n))) return false;
            if (!n) return true;
            BYTE* datos = nullptr;
            DWORD marcas = 0;
            HRESULT hr = captura_->GetBuffer(&datos, &n, &marcas, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) return true;
            if (FAILED(hr)) return false;
            if (marcas & AUDCLNT_BUFFERFLAGS_SILENT) sal.insert(sal.end(), size_t(n) * 2, 0.f);
            else convertir(datos, n, sal);
            captura_->ReleaseBuffer(n);
        }
    }

    void cerrar() {
        if (cliente_) cliente_->Stop();
        if (clienteMudo_) clienteMudo_->Stop();
        soltar(captura_); soltar(cliente_); soltar(mudo_); soltar(clienteMudo_);
        id_.clear();
    }

private:
    static std::wstring idDe(IMMDevice* d) {
        LPWSTR s = nullptr;
        std::wstring r;
        if (SUCCEEDED(d->GetId(&s)) && s) { r = s; CoTaskMemFree(s); }
        return r;
    }

    bool abrir(IMMDevice* disp) {
        id_ = idDe(disp);
        if (FAILED(disp->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cliente_))) return false;
        WAVEFORMATEX* f = nullptr;
        if (FAILED(cliente_->GetMixFormat(&f))) return false;
        bool ok = leerFormato(f)
            && SUCCEEDED(cliente_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2 * UN_SEGUNDO, 0, f, nullptr))
            && SUCCEEDED(cliente_->GetService(__uuidof(IAudioCaptureClient), (void**)&captura_));
        if (ok) abrirMudo(disp, f);
        CoTaskMemFree(f);
        return ok && SUCCEEDED(cliente_->Start());
    }

    // Si nada suena, el loopback no entrega datos. Reproducir silencio lo mantiene andando
    // a la velocidad exacta del dispositivo. Si falla no importa: el grabador rellena los huecos.
    void abrirMudo(IMMDevice* disp, WAVEFORMATEX* f) {
        if (FAILED(disp->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&clienteMudo_))) return;
        if (SUCCEEDED(clienteMudo_->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, UN_SEGUNDO, 0, f, nullptr))
            && SUCCEEDED(clienteMudo_->GetBufferSize(&tamMudo_))
            && SUCCEEDED(clienteMudo_->GetService(__uuidof(IAudioRenderClient), (void**)&mudo_))) {
            alimentarSilencio();
            clienteMudo_->Start();
        } else {
            soltar(mudo_);
            soltar(clienteMudo_);
        }
    }

    void alimentarSilencio() {
        if (!mudo_) return;
        UINT32 usado = 0;
        BYTE* p = nullptr;
        if (FAILED(clienteMudo_->GetCurrentPadding(&usado)) || usado >= tamMudo_) return;
        if (SUCCEEDED(mudo_->GetBuffer(tamMudo_ - usado, &p)))
            mudo_->ReleaseBuffer(tamMudo_ - usado, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    bool leerFormato(const WAVEFORMATEX* f) {
        hz_ = int(f->nSamplesPerSec);
        canales_ = f->nChannels;
        paso_ = f->nBlockAlign;
        bytes_ = f->wBitsPerSample / 8;
        flotante_ = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        DWORD mascara = 0;
        if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
            auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f);
            flotante_ = IsEqualGUID(x->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
            if (!flotante_ && !IsEqualGUID(x->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) return false;
            mascara = x->dwChannelMask;
        } else if (!flotante_ && f->wFormatTag != WAVE_FORMAT_PCM) {
            return false;
        }
        if (!canales_ || !hz_ || (flotante_ ? bytes_ != 4 : (bytes_ < 2 || bytes_ > 4))) return false;

        // Cuánto aporta cada canal a izquierda y derecha (5.1 y 7.1 se mezclan a estéreo).
        izq_.assign(canales_, 0.f);
        der_.assign(canales_, 0.f);
        if (canales_ == 1) { izq_[0] = der_[0] = 1.f; return true; }
        izq_[0] = der_[1] = 1.f;
        if (canales_ == 2) return true;
        int c = 0;
        for (int bit = 0; bit < 18 && c < canales_; ++bit) {
            DWORD b = 1u << bit;
            if (!(mascara & b)) continue;
            constexpr float M = 0.7071f;
            float i = 0, d = 0;
            if (b == SPEAKER_FRONT_LEFT) i = 1;
            else if (b == SPEAKER_FRONT_RIGHT) d = 1;
            else if (b == SPEAKER_FRONT_CENTER) i = d = M;
            else if (b & (SPEAKER_BACK_LEFT | SPEAKER_SIDE_LEFT | SPEAKER_FRONT_LEFT_OF_CENTER)) i = M;
            else if (b & (SPEAKER_BACK_RIGHT | SPEAKER_SIDE_RIGHT | SPEAKER_FRONT_RIGHT_OF_CENTER)) d = M;
            izq_[c] = i;
            der_[c] = d;
            ++c;
        }
        return true;
    }

    float muestra(const BYTE* p) const {
        if (flotante_) { float v; memcpy(&v, p, 4); return v; }
        // PCM de 16, 24 o 32 bits: se alinea a los bits altos de un entero de 32
        uint32_t v = 0;
        for (int i = 0; i < bytes_; ++i) v |= uint32_t(p[i]) << (8 * (4 - bytes_ + i));
        return float(int32_t(v)) / 2147483648.f;
    }

    void convertir(const BYTE* p, UINT32 n, std::vector<float>& sal) const {
        for (UINT32 k = 0; k < n; ++k, p += paso_) {
            float i = 0, d = 0;
            for (int c = 0; c < canales_; ++c) {
                float v = muestra(p + c * bytes_);
                i += v * izq_[c];
                d += v * der_[c];
            }
            sal.push_back(std::clamp(i, -1.f, 1.f));
            sal.push_back(std::clamp(d, -1.f, 1.f));
        }
    }

    IMMDeviceEnumerator* enumerador_;
    IAudioClient* cliente_ = nullptr;
    IAudioCaptureClient* captura_ = nullptr;
    IAudioClient* clienteMudo_ = nullptr;
    IAudioRenderClient* mudo_ = nullptr;
    UINT32 tamMudo_ = 0;
    std::wstring id_;
    int hz_ = 0, canales_ = 0, paso_ = 0, bytes_ = 0;
    bool flotante_ = false;
    std::vector<float> izq_, der_;
};
