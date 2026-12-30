# leaven_nx

Generación de frames de Lossless Scaling (LSFG) para juegos NVN de Nintendo Switch, el escalador Mako y el desbloqueo de
120 Hz en dock, en un plugin de SaltyNX y un overlay propio, `leaven_nx.ovl`. No incluye FPSLocker ni depende de él: si
quieres su limitador de FPS, instálalo aparte.

> **Estado: experimental.** Ya genera frames en consola en Batman: Arkham City y Pokémon Legends: Arceus, pero los dos
> tienen fallos en arreglo y los últimos cambios están sin probar. Lee «Qué está verificado» antes de usarlo.

## Qué hace

- **LSFG x2**: muestra un frame generado después de cada frame real, así que dobla los FPS reales sean los que sean
  (30 → 60, 50 → 100). Es el único modo del overlay. Para ver más de 60 FPS la pantalla tiene que ir a más de 60 Hz.
- **Más de 60 Hz en dock** (**Avanzado** → **Docked refresh (up to 120 Hz)** en el overlay): cualquier refresco de 70 a 120 Hz, con cualquier
  cable o pantalla. Cada refresco nuevo se prueba 10 s y, si no confirmas con ZL + ZR, la pantalla vuelve al anterior.
  Los refrescos confirmados se guardan por pantalla y luego se cambian al momento, también con un juego abierto. En
  OLED indica si sys-dock está instalado. El plugin nunca cambia el refresco por su cuenta.
- **Mako** (escalador espacial): cuando el juego renderiza por debajo de la salida, con los mismos ajustes para dock y
  portátil. Viene apagado, y **en consola da fallos de imagen**. El otro filtro, **FSR 1**, es el de AMD en una sola
  pasada, sin probar aún en consola.
- **Suavizar bordes** (con Mako o FSR 1, apagado de fábrica): endereza los escalones de los bordes inclinados antes de
  escalar, para juegos sin antialiasing. En los que ya lo tienen no aporta nada. La pasada tarda más: entre un 12 y un
  41 % sobre Mako y entre un 29 y un 52 % sobre FSR 1, medido en PC con una GPU de la misma familia.
- **Forma ligera de LSFG** (encendida de fábrica): el frame generado cuesta menos de la mitad de GPU y la imagen cambia
  un poco. Se apaga en **Avanzado** → **Optimizations** → **LSFG: Light form**. Sin probar aún en consola.
- **Optimizaciones de renut**, cada una con su opción (ver `docs/optimizations.md`), y su comprobación A/B byte a byte
  desde el overlay.
- **Perfiles por juego** en `SaltySD/plugins/leaven_nx/profiles/<TID>/profile.ini`; el overlay los guarda.

## Instalación

Necesitas Atmosphère, Ultrahand (o Tesla) y una copia propia de Lossless Scaling.

1. Haz una copia de seguridad de `atmosphere/` y `SaltySD/` de la microSD. Si el paquete incluye SaltyNX, sustituye al
   que tengas, también `SaltySD/exceptions.txt`.
2. Compila el paquete (ver «Compilar») y copia el contenido de `build/switch-release/sd-package/` en la raíz de la
   microSD:
   - `SaltySD/plugins/leaven_nx.elf`: el plugin. Se carga en todos los juegos y no genera nada hasta que lo activas:
     en los que no tienen un perfil activado solo mira la ventana del juego, para el overlay.
   - `SaltySD/plugins/leaven_nx/profiles/`: perfiles.
   - `switch/.overlays/leaven_nx.ovl`: el overlay. Puede convivir con `FPSLocker.ovl`.
   - `switch/leaven_nx/prepare.nro`: prepara los shaders.
   - `switch/leaven_nx/test-pattern.nro`: app de prueba; no hace falta para jugar.
   - Con `-DLSFG_BUILD_SALTYNX=ON`, también `atmosphere/` y el SaltyNX del proyecto, sin el tope de refresco en dock.
     Sin esa opción se usa el SaltyNX que ya tengas.
3. Copia **tu** `Lossless.dll` a `/switch/leaven_nx/Lossless.dll`. Este repositorio no la incluye.
4. Reinicia la consola.
5. **Prepara los shaders** (obligatorio, una sola vez): abre el menú de homebrew, mejor con memoria completa (mantén R
   al abrir un juego), y ejecuta **Preparar shaders LSFG**. Espera a que ponga `8 of 8 configurations prepared` y pulsa
   +. Quedan en `/switch/leaven_nx/cache/`.

**Si tenías la versión anterior, que se llamaba «lsfg switch»**: antes de copiar nada, borra
`SaltySD/plugins/lsfg-switch.elf` y `switch/.overlays/lsfg switch.ovl` (con los dos plugins, los juegos cargarían ambos) y
cambia el nombre de las carpetas `SaltySD/plugins/lsfg-switch` y `switch/lsfg-switch` a `leaven_nx`. Así conservas los
perfiles, `Lossless.dll` y los shaders ya preparados.

## Uso

1. Abre el juego. Si estaba abierto mientras preparabas los shaders, ciérralo antes: se leen al arrancar.
2. En el overlay entra en **leaven_nx** y activa **LSFG**. Se guarda solo en el perfil del juego.
3. La primera vez, reinicia el juego.

La página principal solo tiene **LSFG**, **Escalador** y **Avanzado**, donde está todo lo demás. Lo que cambies en
**Avanzado** vale al momento, pero solo se guarda con **Save as this game's profile**. Sus textos están en inglés.

Si dice que falta memoria (`not enough memory`), mueve la **Memory bar** de **Avanzado**: son los MB que puede tener
el generador, y se hace de las líneas que quepan. Se mueve con el juego en marcha, pero la primera vez hay que guardar el
perfil y reiniciar. Sube poco a poco: si se le quita demasiado, el juego puede cerrarse. En **Auto** no cambia nada.

El escalador viene apagado. Para probarlo, pon **Modo** en **Automático** en **Escalador**: vale para dock y portátil, y
se guarda solo.

Para más de 60 Hz: con la consola en el dock y **sin ningún juego abierto**, entra en **leaven_nx** → **Avanzado** →
**Docked refresh (up to 120 Hz)** → **Try 120 Hz**. Si se ve bien, pulsa ZL + ZR antes de 10 s. Después se elige en **Unlocked: set now**.

Por defecto: red Performance, forma ligera, generado escalado una sola vez, flow 1/4, baja latencia y generador a un máximo de 720 líneas.

| Problema | Qué hacer |
|---|---|
| `Runtime: not answering` | SaltyNX o el plugin no se cargaron: comprueba `/SaltySD/plugins/leaven_nx.elf` y reinicia la consola |
| `no shader cache` | Prepara los shaders y reinicia el juego |
| `too few window textures` | Guarda el perfil activado y reinicia el juego; comprueba que el perfil no tenga `window_textures = off`. Si `overlay-dump.txt` dice `failure not enough memory`, dale memoria en el overlay, en **Avanzado**, **Memory at the next start**: **Set aside for this game** (`reserve_mb` en `[presentation]` del perfil, 0-128) la aparta antes de arrancar el juego para las texturas, deko3d y las imágenes del generador; **Plugin asks for** dice cuánta. Si entonces el juego se cierra al abrirlo porque reparte toda su memoria en ese momento (Tears of the Kingdom), activa **Take it from the running game** (`reserve_when = running`): antes de arrancar no se aparta nada y el plugin toma hasta esos MB con el juego en marcha, de los que le quedan por mapear. Solo se puede en juegos que mapean memoria mientras se juega; en los demás pone «Not in this game». Con el juego cerrado, las dos se cambian en **Memory set aside per game**. Si el volcado dice `not enough memory for generation` o `not enough memory left after the build`, súbelo o baja `height_docked`/`height_handheld` en `[lsfg]` (resolución del generador, menos memoria); si cae el vídeo del juego (`NvMMLiteOpenBlock`, "Could not get NVDEC Channel handle") con la generación activa, no es memoria: era el `/dev/nvmap` propio de deko3d en la sesión nvdrv del juego, que dejaba sin validez el del juego para canales nuevos. deko3d usa ahora el del juego (`nv_service.c`). `nv_memory_mb` sigue disponible pero no hace falta |
| Tirones | Baja **Generator height** (720 → 540 → 480) |
| Imagen rara | Apaga **LSFG: Light form** y pon el **Escalador** en **Apagado**; **Emergency bypass** lo apaga todo al momento |
| El juego no arranca | Borra `/SaltySD/plugins/leaven_nx.elf` |

El registro está en `/SaltySD/leaven_nx.log` (solo de juegos con el perfil activado). Para 120 Hz en dock con una OLED hace falta
[sys-dock](https://github.com/masagrator/sys-dock).

## Compatibilidad

| Juego | Title ID | Texturas de ventana | Estado |
|---|---|---|---|
| Batman: Arkham City | `01003F00163CE000` | 3 | genera; bajones y calidad en arreglo |
| Pokémon Legends: Arceus | `01001F5010DFA000` | 2 | genera (28,9 reales → 58 mostrados en dock); tirones en arreglo |
| Paper Mario: La Puerta Milenaria | `0100ECD018EBE000` | 2 | sin probar |
| Xenoblade Chronicles 2 | `0100E95004038000` | desconocido | sin probar |
| Cualquier otro juego NVN | — | — | el plugin se carga; sin probar |
| Juegos Vulkan | — | — | no soportado (solo NVN) |

## Compilar

Requiere devkitPro (devkitA64, libnx, deko3d, y switch-curl, switch-zlib y switch-mbedtls; devkitARM solo para
SaltyNX), CMake ≥ 3.22, Ninja, bison, flex y Python 3 con el módulo `mako` (el de plantillas de Python, no el
escalador). La primera configuración descarga dependencias de internet.

En Windows, usa la shell msys2 de devkitPro:

```sh
export DEVKITPRO=/opt/devkitpro
cmake --preset switch-release            # añade -DLSFG_BUILD_SALTYNX=ON para incluir el SaltyNX del proyecto
cmake --build --preset switch-release
cmake --build --preset switch-release --target sd-package
```

Si falla con «the mako module is not available», `python-mako` está instalado para otra versión de Python. Indica su
ruta antes de configurar, por ejemplo: `export PYTHONPATH=/usr/lib/python3.14/site-packages`.

Tests de PC, con un compilador de C++20: `cmake --preset host-debug && cmake --build build/host-debug && ctest --test-dir
build/host-debug`.

De `third_party/` solo `uam-bridge` hace falta para compilar y está en el repositorio; el resto son clones de
referencia que git ignora. La ruta del proyecto puede tener espacios.

## Qué está verificado

- **En PC**: pasan los 12 tests (ondas: 84 → 41 barreras en x2 con el mismo resultado que el orden del grafo; política
  de modos; perfiles; Mako aritmético; caché).
- **En consola**: el plugin se carga, los hooks de NVN funcionan y se generan frames en los dos juegos de la tabla. En
  Batman, unos 6,3 ms por frame generado a 1280×720 y 60 FPS mostrados (30 reales + 30 generados).
- **Sin verificar**: el overlay propio y la página **Docked refresh** (nuevos, sin FPSLocker); los últimos arreglos de ritmo, bajones y pantalla negra; la ganancia de cada optimización
  (`docs/perf.md`); la comprobación A/B en GPU; HOME, suspensión y cierre sin cuelgues; y la detección de sys-dock.

El detalle de cada prueba está en `docs/progress.md`.

## Créditos y licencia

GPL-3.0-or-later. Detalle completo en `THIRD_PARTY_NOTICES.md`. `third_party/uam-bridge` conserva su licencia
GPL-2.0-or-later.

- **PalindromicBreadLoaf**: [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) y lsfg-deko3d, la base.
- **ChanseyIsTheBest**: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), las
  optimizaciones de LSFG y Mako.
- **NaGaa95**: Cemu-nx.
- **lemasterxar5**: el modo de baja latencia.
- **eugeniosegala**: [MAKO](https://github.com/eugeniosegala/MAKO).
- **masagrator**: [SaltyNX](https://github.com/masagrator/SaltyNX) y el método del desbloqueo de refresco de
  [FPSLocker](https://github.com/masagrator/FPSLocker). **masagrator ha dado permiso para usar el limitador de frames
  y el desbloqueo de 120 Hz en este proyecto.**
- **ppkantorski**: [libultrahand](https://github.com/ppkantorski/libultrahand), la interfaz del overlay.

Lossless Scaling es de sus autores; leaven_nx no incluye `Lossless.dll` ni su caché de shaders.
