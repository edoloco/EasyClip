<p align="center"><img src="assets/logo.svg" width="128" alt="Logo de Easy Clip: una cámara grabando un PC"></p>

# Easy Clip

App portátil para Windows que graba la pantalla en MP4, con o sin el sonido del PC. Es la compañera de Easy Cap, que graba solo el audio.

<img src="docs/captura.png" width="320" alt="Ventana de Easy Clip">

## Usarla

1. Descarga [`dist/EasyClip.exe`](dist/EasyClip.exe) y déjala donde quieras, también en un pendrive. No se instala.
2. Elige **Pantalla completa** o **Una parte**. Con la segunda, arrastra el mouse sobre lo que quieres grabar.
3. Elige **Con sonido** o **Sin sonido** y presiona **Grabar**.
4. La ventana se reduce a una barra con el tiempo y los botones **Pausar** y **Detener**. El MP4 queda en la carpeta `Grabaciones`, junto al programa.

<img src="docs/barra.png" width="372" alt="Barra de Easy Clip mientras graba">

| Atajo mientras graba | Acción |
| --- | --- |
| Ctrl + Shift + F9 | Detener y guardar |
| Ctrl + Shift + F10 | Pausar o continuar |

Requiere Windows 10 u 11 de 64 bits.

- La barra se puede arrastrar y no aparece en el video. En Windows 10 anterior a la versión 2004 no se puede ocultar: si estorba se minimiza, y se detiene con el atajo.
- Con varias pantallas, **Pantalla completa** graba la pantalla donde está la ventana de Easy Clip.
- El video es H.264 a 30 cuadros por segundo. Las pantallas de más de 3840 × 2160 se reducen a ese tamaño.
- Si cierras la ventana mientras graba, primero termina de guardar el video.
- Si el PC se apaga de golpe, el video en curso se pierde.
- En pendrives FAT32 la grabación se detiene y se guarda al acercarse a 4 GB, el máximo de ese formato.
- Graba el sonido del PC, no el micrófono. Los videos con protección de copia pueden salir en negro.

La primera vez, Windows puede mostrar "Windows protegió su PC" porque el programa no tiene firma digital. Se abre con **Más información > Ejecutar de todas formas**.

## Compilar

Desde Linux o WSL (Debian/Ubuntu):

```bash
sudo apt install g++-mingw-w64-x86-64 librsvg2-bin imagemagick
./compilar.sh
```

| Archivo | Qué hace |
| --- | --- |
| `src/grabador.cpp` | Captura la pantalla y crea el MP4 con los codificadores de Windows (Media Foundation) |
| `src/salida_audio.h` | Captura el sonido del PC (WASAPI loopback) |
| `src/selector.cpp` | Elegir la parte de la pantalla y su marco verde |
| `src/main.cpp` | Ventana, barra, botones y preferencias |
| `assets/` | Logo en SVG; `logo-chico.svg` es para íconos de 16 y 24 px |
