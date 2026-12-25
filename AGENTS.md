# LightCut: guía para agentes

App nativa C++17/Win32 que corta y une MP4, MOV y M4V sin recodificar. Un solo .exe portable.
Sin FFmpeg, .NET, WebView, red, telemetría, servicios ni permisos de administrador.
Diseño y decisiones: `SPEC.md`.

## Comandos

| Comando | Para qué |
|---|---|
| `scripts\build.bat` | Compila `build\LightCut.exe` y las pruebas; imprime `TEST_OK` y `BUILD_OK`. Falla si el exe pasa de 500 KB o importa DLL ajenas a Windows |
| `scripts\package.ps1` | ZIP portable, `.exe` suelto y sus SHA-256 en `build\dist` |
| `bash src/tests/make_media.sh carpeta` | Genera los videos de prueba (requiere FFmpeg) |
| `python src/tests/make_camera.py carpeta` | Fabrica archivos como los de iPhone, Android y GoPro |
| `python src/tests/verify_cuts.py build\LightCut.exe carpeta "" 1/4` | Matriz de cortes, por partes |
| `python src/tests/verify_camera.py build\LightCut.exe carpeta` | Sensores, subtítulos y datos privados |
| `python src/tests/verify_frag.py build\LightCut.exe carpeta` | MP4 fragmentados, muestra por muestra y sin depender de FFmpeg |
| `bash scripts/fuzz.sh 100000 src/tests/seeds/*` | Fuzzing con ASan/UBSan (Linux o WSL) |
| `python src/tests/bench.py exe grande.mp4 dos_horas.mp4 carpeta` | Velocidad de exportación y memoria; `bench_ui.py` mide arranque y apertura |
| `python src/tests/shots.py exe salida.png [archivos] -- acciones` | Capturas reales de la ventana |

## Reglas

- `src/core` no llama a Windows: se compila en Linux para el fuzzing.
- Sin excepciones ni RTTI. Sin iostream, locale, regex, filesystem ni thread. Sin dependencias.
- Un `static` local con inicialización no constante arrastra ~130 KB de libstdc++: evitarlo.
- Todo número leído de un archivo es hostil: nunca dimensiona memoria ni bucles sin contrastarlo con el tamaño del archivo. Sumas y escalas con `clamp_time` y `rescale`.
- Todo bucle cuya cantidad de vueltas dependa del archivo gasta con `Source::spend`; lo cuadrático se ataca con archivos en `src/tests/slow`.
- `cap` y `spend` viven en el `Source`: durante una exportación la ventana no puede usar los documentos.
- La app nunca abre el original para escribir ni reemplaza un archivo existente.
- Todo cambio en `mp4_reader`, `mp4_plan` o `mp4_writer` exige matriz de cortes y fuzzing completos.
- Textos con `tr(español, inglés)`. Español neutro. Nada se comunica solo con color.
- Cada control nuevo se agrega en `layout_*`: de ahí salen dibujo, teclado, ratón y UI Automation.
- Versión: solo en `src/app_version.h` (y `resources/app.manifest`).

## Códigos de salida del modo automático

0 correcto, 1 correcto con avisos, 2 error.
