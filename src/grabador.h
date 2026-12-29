// Motor de grabación: captura la pantalla (GDI) y, si se pide, el sonido del PC, y los guarda
// en MP4 (H.264 + AAC) con los codificadores que trae Windows (Media Foundation).
#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <thread>

struct Pedido {
    std::wstring archivo;
    RECT zona;        // en píxeles del escritorio virtual
    bool sonido;
};

class Grabador {
public:
    // Al terminar (por detener() o por un error) envía `mensaje` a `ventana`.
    Grabador(HWND ventana, UINT mensaje) : ventana_(ventana), mensaje_(mensaje) {}
    ~Grabador() { detener(); esperar(); }

    void iniciar(const Pedido& p);
    void pausar(bool si) { pausado_ = si; }
    void detener() { parar_ = true; }
    void esperar() { if (hilo_.joinable()) hilo_.join(); }

    double segundos() const { return segundos_; }
    // Leer solo después de esperar()
    const std::wstring& aviso() const { return aviso_; }
    bool guardado() const { return guardado_; }

private:
    void trabajar(Pedido p);
    std::wstring grabar(const Pedido& p);

    HWND ventana_;
    UINT mensaje_;
    std::thread hilo_;
    std::atomic<bool> parar_{false}, pausado_{false};
    std::atomic<double> segundos_{0};
    std::wstring aviso_;
    bool guardado_ = false;
};
