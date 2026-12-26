# LightCut: especificación técnica

Corta y une MP4, MOV y M4V sin recodificar. Windows 10 22H2 y 11 x64. Prioridades, en
orden: no dañar ni perder un video, ser liviano, ser rápido, ser simple.

## Arquitectura

```
src/core      sin llamadas a Windows; se compila también en Linux para el fuzzing
  bytes.h, io.h       enteros, escalas de tiempo con __int128, interfaces Source, Sink y Progress
  mp4_reader          índice MP4: cajas, tablas, Cursor (recorre muestras sin cargar las tablas)
  mp4_plan            segmentos pedidos -> bloques, muestras, tiempos y ediciones; navegación por fotograma
  mp4_writer          escribe el índice y copia los datos; vuelve a leer la salida y la compara con el plan
  cli, json, format   modo automático y textos
  sound               volumen de entrada, limitador y cambio de frecuencia de muestreo
  new_sound           guardar con otro volumen: ubica el sonido decodificado en el corte y reemplaza su pista en el plan
src/platform  archivo, exportación segura, configuración, vista previa (IMFMediaEngine),
              sound_encoder (decodifica y codifica el sonido con los códecs de Windows)
src/ui        ventana, lienzo (DirectWrite + formas propias), temas, UI Automation, textos ES/EN
src/tests     unitarias, matriz de cortes, fuzzing, mediciones
```

Un corte pasa siempre por `open_movie` → `make_plan` → `export_movie` → `validate_output`.
La ventana y `--in/--out` usan exactamente el mismo camino.

### Decisiones

| Tema | Decisión | Motivo |
|---|---|---|
| Tablas | Se leen por ventanas de 64 KB y se recorren con un cursor con puntos de control | Un archivo no puede pedir memoria con números inventados; 2 h de video usan < 2 MB |
| Índice de salida | Se emite dos veces: contar y escribir | No hace falta tener el `moov` completo en memoria |
| Trabajo | `Source::spend` cuenta los pasos y `cap` los limita según el tamaño del índice | Un archivo de 1 MB pensado para eso tuvo ocupado al motor 52 s; ahora se rechaza en 0,1 s. Los videos reales medidos gastan menos del 3 % del tope |
| Copia | Lectura con caché, escritura sin caché, dos hilos y 4 búferes de 4 MB | Supera a `CopyFileEx` sin llenar la caché del sistema |
| Datos | Mismo orden relativo que en el origen | La copia es casi una lectura continua |
| Excepciones | Sin ellas; `src/runtime.cpp` reemplaza las partes de libstdc++ que las arrastran | 337 → 116 KB en el primer motor |
| Media Foundation | Se carga al abrir un video, en otro hilo | La ventana vacía no la paga y la línea de tiempo aparece antes |
| Volumen | Entrada (±30 dB) → limitador con techo en 0 dB → salida. Al archivo solo llega la entrada, y solo si se pide | Aplicarlo obliga a recodificar el sonido. La salida es cómo escucha cada uno |
| Guardar con otro volumen | El plan de siempre, con la pista de sonido cambiada por otra que está en un archivo auxiliar | El video, los demás datos, la escritura y la validación siguen el mismo camino que un corte normal |
| Techo al guardar | -1 dB | El AAC puede sobrepasar lo que recibe: con +30 dB quedan 3 muestras de un millón apenas sobre 0 dB |
| Sonido decodificado de más | Cada tramo se decodifica desde 0,1 s antes, y eso se descarta | Un códec necesita lo anterior para arrancar bien |
| Sonido espacial de iPhone (APAC) al recodificar | No se conserva, y se avisa antes | Windows no lo lee, y copiarlo dejaría una pista con el volumen viejo. La estéreo trae el mismo sonido |
| Modo de tiempo real del reproductor | Activado | El sonido se procesa con 0,2 s de anticipación en vez de 0,7: mover la entrada se oye enseguida. En 4K a 60 fps no pierde fotogramas |
| Bucle | Al llegar al final de lo marcado: pausa, búsqueda y, cuando termina, reproducción | Buscando en marcha, a veces la búsqueda no termina nunca y la imagen queda negra |

## Reglas de corte

- El inicio cae en el fotograma clave anterior y la diferencia se muestra antes de cortar.
- "Inicio exacto" conserva los datos desde la clave y oculta el sobrante con `elst`. Dos avisos:
  hay reproductores que lo ignoran, y lo oculto sigue dentro del archivo.
- El final es exacto. Si hay fotogramas B, se copian los que hagan falta para decodificar el último y la edición termina donde se pidió.
- GOP abierto: los fotogramas que se ven antes que la clave se quitan. En un empalme HEVC, la clave CRA pasa a BLA_N_LP, el cambio previsto por el estándar.
- Quitar una parte es exportar dos segmentos en un archivo. Todo empalme empieza en una clave que esté dentro de lo que se quita; si no la hay, se explica y no se corta.
- Unir exige el mismo códec, resolución, configuración y orientación.
- Audio: se copia desde el paquete anterior (preparación del decodificador) y la edición lo alinea con error ≤ 1 ms.
- Audio tras un empalme, en códecs con pocas muestras independientes (el espacial de iPhone): se retoma en la próxima, porque la anterior haría oír lo que se quitó. No hace falta esperar si la parte sigue donde quedó la anterior o si la muestra cae en un tramo oculto. Si el silencio pasa de 0,1 s, se avisa.
- Sensores y subtítulos tras un empalme: la muestra ya empezada dura solo lo que le queda, para que las siguientes no se atrasen. Un subtítulo que terminó antes que su video se borra con una muestra vacía de su pista o de la siguiente; un hueco en `elst` no sirve, porque FFmpeg lo ignora.
- Se conservan pistas, rotación, color, HDR, fechas y ubicación. Lo que no se puede conservar se avisa antes, también el sonido o texto que queda fuera de la duración del video.
- "Quitar ubicación y datos personales" elimina fechas, `udta`, `meta`, `uuid`, nombres de pista y de codificador, y las pistas de datos y de subtítulos (hay drones que guardan ahí la ruta GPS). Los subtítulos quitados se avisan. No analiza lo que la cámara haya puesto dentro del propio flujo de video.

### Empalmes: lista de edición o fotograma clave

Corte 0–3 s y 8–12 s de un H.264 con fotogramas B y tiempo impreso en la imagen
(la clave previa a 8 s está en 6,83 s):

| Reproductor | Edición múltiple (continúa en 8,00) | Empalme en clave (continúa en 6,83) |
|---|---|---|
| FFmpeg 8.0.1 | Video corrido hasta 100 ms (733 ms en VFR) y audio hasta 21 ms | Exacto |
| Chromium (Edge) | Se pierden 2 fotogramas antes de la unión | Exacto |
| VLC 3.0.24 | Deja ver un fotograma oculto (7,967) | Exacto |

**Elegido: empalme en clave con una sola edición.** La primera versión, con ediciones múltiples,
fallaba en 40 de 292 casos (por eso y por el GOP abierto de H.264); la actual, en ninguno. La diferencia con lo pedido se muestra antes de cortar.

### Inicio exacto según el reproductor

| Reproductor | ¿Lo respeta? |
|---|---|
| FFmpeg, ffplay | Sí |
| Chromium (Edge; Chrome usa el mismo motor) | Sí |
| VLC 3.0.24 | No: muestra desde la clave |
| Media Foundation (motor de Películas y TV) | No: muestra desde la clave |
| Teléfonos | Sin probar |

Media Foundation ignora `elst` si tiene una entrada; con dos o más la aplica, pero descarta los huecos.
Consecuencias en LightCut:

- La vista previa convierte los tiempos (`FrameNav::mf_shift`): el fotograma mostrado es el que se marca.
- El primer fotograma de cada corte conserva el retraso respecto de su dts que tenía el original
  (`spread_head`). Sin esto, un corte VFR quedaba con el audio corrido 380 ms en esos reproductores; ahora, 20 ms o menos.

## Seguridad de los archivos

1. El original se abre solo para lectura. El destino se compara por identidad de archivo, no por nombre: un enlace duro también se rechaza. Nunca se reemplaza un archivo existente.
2. Antes de empezar: espacio libre y límite de 4 GB de FAT32.
3. Se escribe un temporal en la carpeta de destino, se vuelve a leer su índice completo y se compara muestra por muestra con el plan (tamaño, duración, orden, clave, posición).
4. Solo entonces se renombra. Si se cancela o falla algo, el temporal se borra. Mientras se escribe está marcado para borrarse, así que también desaparece si el proceso muere.
5. `--json` solo reemplaza un archivo vacío o un informe anterior de LightCut.

## Casos borde

| Caso | Comportamiento |
|---|---|
| MKV, AVI, cifrado | Mensaje claro, sin abrir |
| MP4 fragmentado (OBS) | Se leen las muestras del `moov`, si las hay, y después los `moof`/`traf`/`trun`; el corte se escribe como MP4 normal con tablas |
| Tiempos de los fragmentos | Los da `tfdt`: si hay un hueco, la muestra anterior dura más. Si un fragmento dice empezar antes que la última muestra ya leída, se ignora su hora y se avisa |
| Vista previa de un fragmentado | Windows no llega al último fragmento ni pasa de lo que trae el `moov`. Se le entrega un índice normal hecho en memoria, seguido del archivo original, sin copiar nada a disco |
| Grabación fragmentada interrumpida | Se usa lo que llegó a guardarse y se avisa |
| Códec que Windows no reproduce (HEVC sin extensión) | Se corta por tiempo; se explica cómo habilitarlo |
| Sin audio, varios audios, subtítulos, código de tiempo | Se conservan; lo que no se puede, se avisa |
| Unir con códec, resolución, configuración u orientación distinta | Se explica qué difiere y en qué archivo |
| Quitar un tramo sin una clave donde empalmar | Mensaje según el caso: ampliar la parte, o el video solo se puede recortar por los extremos (H.264 de GOP abierto) |
| Audio que termina antes del inicio exacto | La pista no se copia: no quedaría nada que oír |
| Más de 1000 ediciones por pista, 64 pistas o 50 millones de muestras con tamaño propio | Mensaje: supera los límites admitidos |
| Edición original con parte oculta | No se revela al cortar |
| Salida > 4 GB | `co64` |
| Índice con tablas que no coinciden | Se usa la parte común y se avisa |

## Riesgos y límites conocidos

- Vista previa: Media Foundation no muestra los últimos 1 o 2 fotogramas de archivos con fotogramas B. El corte sí los incluye.
- Vista previa: si el archivo retrasa una pista con un hueco inicial, Media Foundation la reproduce sin ese retraso. El corte sí lo conserva.
- Bucle: el reproductor tarda en detenerse. Al final de cada vuelta puede faltar o sobrar un fotograma; en 4K a 60 fps, sobrar hasta tres. El corte es exacto.
- Memoria con vista previa: la mayor parte es del decodificador de Windows y del controlador de video, fuera del control de la app.
- Sensores: si una pista de datos termina antes que su parte, su último dato se mantiene hasta el siguiente. En pistas de datos con `ctts`, que no se conocen en cámaras, el empalme puede correrse unas décimas.
- GoPro: la pista `fdsc`, que la cámara usa para reparar grabaciones dañadas, no se conserva porque sus muestras no tienen duración. Se avisa.
- Unir se rechaza si un subtítulo en la escala de FFmpeg (1.000.000) termina más de 71 minutos antes que su video.
- GCC 15.2 falla con LTO en varias particiones: se usa `-flto-partition=one`.

## Pruebas

| Qué | Cómo |
|---|---|
| Unitarias | `scripts\build.bat` → `TEST_OK`: formato, CLI, JSON, plan, exportación, cancelación, no tocar el original, 9 archivos dañados y 3 hechos para demorar |
| Cortes | `src/tests/verify_cuts.py`: por corte, MD5 de cada fotograma, tiempos, desfase de audio por correlación de ruido, ffprobe sin errores |
| Cámaras | `src/tests/make_camera.py` arma archivos con la estructura de iPhone, Android y GoPro; `verify_camera.py` comprueba sensores, vínculos, subtítulos y que no quede ningún dato privado |
| Archivos hostiles | `scripts/fuzz.sh` con ASan y UBSan |
| Ventana | `src/tests/shots.py` (capturas), `uia.ps1` (accesibilidad), `bench_ui.py` (arranque y memoria) |
| Motor | `src/tests/bench.py` (velocidad y memoria), `mf_times.cpp` y `raw_offset.py` (reproductores que ignoran `elst`) |

## Mediciones

Versión 0.1.0. Ryzen 9 9900X, 64 GB, SSD NVMe NTFS, Windows 11 Pro (compilación 26300), monitor a 100 %.
Mediana de 7 ejecuciones con `bench.py` y `bench_ui.py`; el archivo de origen ya estaba en la caché del sistema.

| Qué | Límite | Medido |
|---|---|---|
| Tamaño del .exe | 500 KB (meta: 250 KB) | 249,5 KB |
| Ventana vacía lista | 150 ms | 58 ms (51–78) |
| Memoria privada con la ventana vacía | 10 MB | 5,6 MB |
| Video de 2 h: del arranque a la línea de tiempo | 300 ms | 123 ms (109–141) |
| Exportar 5,23 GB frente a `CopyFileEx` | 80 % | 98 % y 161 % en dos rondas (1,50 y 2,66 GB/s) |
| Memoria privada máxima al exportar | 50 MB | 18,4 MB |
| Memoria privada con vista previa | se informa | 107–191 MB al abrir un video real de 720p a 1440p; hasta 245 MB tras arrastrar. Fabricado en 4K a 60 fps, H.264: 200–274 MB |
| Procesador en pausa o minimizada | se informa | 0–0,5 % de un núcleo |
| Procesador al reproducir | se informa | 7–9 % de un núcleo (menos de 0,5 % del equipo) |
| Procesador al arrastrar sin parar | se informa | 55–110 % de un núcleo según la toma (2–5 % del equipo) |

La memoria con vista previa es casi toda del decodificador de Windows. Tras abrir 60 veces el mismo video, reproducir y buscar, no crece:
de 150 a 158 MB en 1080×1920 y de 243 a 249 MB en 1440p, con objetos gráficos y asas estables.

## Revisiones

Código escrito con Claude Opus 5.6 y revisado por agentes que no lo escribieron. Los dos primeros volvieron a revisar las correcciones de su informe:

- **Motor e interfaz, Claude Opus 5.6:** 15 hallazgos y 10 más en la segunda vuelta, todos corregidos. Las correcciones de la segunda vuelta pasaron las pruebas, pero nadie más las revisó. Los más graves: quitar una parte podía repetir el comienzo, unir no miraba la orientación y `--json` podía reemplazar un archivo.
- **Seguridad del lector, Claude Fable 5.2:** 9 hallazgos y una regresión en la segunda vuelta, corregidos. Sin corrupción de memoria ni forma de tocar el original; varios archivos pequeños podían congelar la app.

- **Barra de la selección y botones «Empezar aquí» y «Terminar aquí», Claude Opus 5.6:** 7 fallas y 2 detalles menores, corregidos y
  comprobados con las pruebas del revisor; nadie más revisó esas correcciones. Ninguna afectaba al archivo exportado.

- **Sensores, subtítulos y sonido tras un empalme, Claude Opus 5.6:** el primer arreglo tenía 3 regresiones y 4 casos sin cubrir. Todos
  corregidos y convertidos en pruebas de `verify_camera.py`; nadie más revisó la versión final. Matriz y fuzzing se repitieron completos.

Uso al azar (ratón, teclado, rueda, zoom, deshacer, abrir y exportar; se dejan fuera los controles que abren diálogos, el Explorador o el
portapapeles): encontró un cierre inesperado al quitar el video con un arrastre a medias, presente desde la primera versión. Corregido: 12
semillas distintas, unas 110.000 acciones y 61 exportaciones sin fallas.

Videos reales: 100 cortes al azar sobre 25 archivos H.264 de grabador de pantalla y de editor (720p a 1440p, 30, 59,94 y 60 fps,
horizontales y verticales). Salieron 99, con fotogramas idénticos y audio a menos de 0,02 ms; el otro no tenía clave y se rechazó bien.
En un empalme puede faltar hasta un paquete de audio (unos 23 ms).

Cámaras: siete archivos fabricados con la estructura de iPhone (HEVC de 10 bits HLG con Dolby Vision 8.4 declarado, sonido espacial, `mebx`),
Android (velocidad variable, `mett`) y GoPro (`gpmd`, `tmcd`, `fdsc`), más dos capítulos para unir: 126 de 126 cortes. Con sensores,
subtítulos y 150 cortes al azar: 256 de 256; la versión anterior a esos arreglos pasaba 91.

Grabaciones reales: las muestras públicas de GoPro HERO5, HERO6, HERO7, HERO8 y MAX (`gopro/gpmf-parser`, H.264, 480p, 10 a 35 s): 90 de 90
cortes, 69 de 69 comprobaciones de sensores y datos privados, y 6 uniones entre modelos compatibles; las otras 14 se rechazan por resolución o
configuración distinta. Con ellas se vio que `fdsc` se perdía sin aviso, y que el atraso de sensores tras un empalme ocurría en las cinco.
Ventana: 3 semillas, unas 30.000 acciones y 13 exportaciones sin fallas. Los videos no están en el repositorio.

Guardar con otro volumen: 27 formatos de sonido (AAC de 16 a 96 kHz, mono, 5.1, MP3, Opus, AC-3, E-AC-3, µ-law, PCM y fragmentados) en 4 tipos de
corte. El video sale idéntico, el sonido con menos de 1 ms de desfase y el volumen pedido. Windows no lee el ALAC, el FLAC ni los 4 canales de esos
archivos: se explica y no se guarda nada. Costo: 10 minutos en 7,5 s con 22 MB; 40 minutos en 33 s con 29 MB; un poco más de un núcleo.

Sin probar: grabaciones reales de iPhone y Android, HEVC real de cualquier cámara, capítulos reales de GoPro y la vista previa de HEVC: el equipo de pruebas no tiene la extensión de Windows, y la app lo explica y deja cortar.

Matriz de cortes: 302 de 302, desfase de audio máximo de 0,042 ms. Fuzzing: 1.000.000 de archivos dañados sin fallas con ASan y UBSan.
