#pragma once
#include <windows.h>

// Muestra el escritorio oscurecido para arrastrar un rectángulo. false = se canceló (Esc o clic derecho).
bool elegirZona(HINSTANCE inst, RECT& zona);

// Marco verde alrededor de la zona que se está grabando (queda por fuera, no sale en el video).
HWND crearMarco(HINSTANCE inst, const RECT& zona);
