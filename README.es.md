# LightCut

[English](README.md)

Corta y une videos MP4, MOV y M4V **sin recodificar**, incluidos los MP4 fragmentados (como las grabaciones de OBS): la calidad no cambia y tarda lo mismo que copiar el archivo.
Un solo .exe portable para Windows 10 22H2 y 11 de 64 bits. Sin instalación, red, telemetría ni permisos de administrador.

![LightCut](docs/screenshots/main-window-es.png)

## Descargar

- [**LightCut.exe**](https://github.com/LightSuite/LightCut/releases/latest/download/LightCut.exe): un solo archivo; descárgalo y ábrelo.
- El ZIP y las sumas SHA-256 están en [Releases](https://github.com/LightSuite/LightCut/releases/latest).

El .exe no está firmado y Windows puede mostrar un aviso de SmartScreen la primera vez. Para comprobar que lo compiló GitHub desde
este código: `gh attestation verify LightCut.exe --repo LightSuite/LightCut`.

## Uso

1. Suelta un video en la ventana.
2. Busca en el video dónde empezar y pulsa **Empezar aquí**; luego, dónde terminar y pulsa **Terminar aquí**.
   También puedes arrastrar las manijas de la línea de tiempo. Para mover lo marcado sin cambiar su duración,
   arrastra la barra que une las manijas. Con **Bucle** activado se repite solo lo marcado.
   **Entrada** sube o baja el sonido del video, con un limitador que evita que sature, y **Salida** es el
   volumen con que lo escuchas. Ninguno cambia el archivo, salvo que marques **Aplicar Entrada al guardar**:
   entonces el corte se guarda con ese volumen. Solo se recodifica el sonido (AAC); el video se copia intacto.
3. Pulsa **Cortar**. El resultado queda junto al original, que nunca se modifica.

Con **Quitar lo marcado** se elimina una parte del medio. Suelta varios videos a la vez para unirlos.

### Por qué el corte puede empezar un poco antes

Sin recodificar, un video solo puede empezar en un *fotograma clave* (las marcas bajas de la línea de tiempo).
LightCut usa el anterior y te muestra la diferencia antes de cortar. **Inicio exacto** oculta ese sobrante, con dos límites:
VLC y Películas y TV lo muestran igual, y lo oculto **sigue dentro del archivo**, así que no sirve para borrar algo privado.

### Atajos

| Tecla | Acción |
|---|---|
| Espacio | Reproducir o pausar |
| I, O | Empezar o terminar en el fotograma que ves |
| ← → | Un fotograma (con Mayús, fotograma clave) |
| ↑ ↓ | Volumen |
| M | Silenciar |
| Tab | Recorrer los controles; las flechas mueven el control enfocado |
| Ctrl + L | Repetir lo marcado |
| Ctrl + A | Marcar todo el video |
| Z, X | Acercar a lo marcado, ver todo |
| + −, Ctrl + rueda | Acercar o alejar la línea de tiempo |
| Ctrl + Z, Ctrl + O | Deshacer, abrir |
| F1 | Ver los atajos en la app (o el botón **Atajos**) |
| Ctrl + Mayús + R, Ctrl + S | Cortar, cortar y guardar como |

### Línea de comandos

```
LightCut.exe video.mp4 --in 17.3 --out 41.7 --o salida.mp4 [--exact] [--gain 6] [--strip-metadata] [--json info.json]
```

Repite `--in` y `--out` para conservar varias partes, o indica varios archivos para unirlos. `--dry-run` solo informa.
`--gain` guarda el sonido con otro volumen, de -30 a 30 dB, y para eso lo recodifica.
Devuelve 0 si salió bien, 1 si hay avisos y 2 si hubo un error.

## Límites de la versión 0.1

No admite MKV ni AVI, y no aplica efectos ni recodifica el video. Cambiar el volumen al guardar funciona con sonido mono, estéreo
o 5.1 que Windows sepa leer. Para ver videos HEVC, Windows necesita la
extensión de Microsoft Store; sin ella se pueden cortar igual, guiándose por el tiempo.

## Compilar

Con [MSYS2](https://www.msys2.org) y el paquete `mingw-w64-ucrt-x86_64-gcc`:

```
scripts\build.bat
```

Diseño, decisiones y mediciones en [SPEC.md](SPEC.md). Licencia [MIT](LICENSE).
