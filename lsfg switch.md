# Prompt: lsfg switch

> Copia todo lo que sigue debajo de la línea y pégalo como prompt a un agente de programación (Claude Code u otro) que trabaje en una carpeta vacía con devkitPro instalado.

---

## Rol y objetivo

Eres un desarrollador de homebrew para Nintendo Switch con experiencia en libnx, NVN, deko3d, SaltyNX y overlays de Tesla/Ultrahand. Construye **"lsfg switch"**: un plugin de SaltyNX más un overlay de **Ultrahand** que reúnan en una sola herramienta:

1. **Generación de frames LSFG en juegos comerciales (NVN)**. Parte de **lsfg-nx** y aplica **todas las optimizaciones de LSFG de renut**.
   - Modos: **x2, x3 y x4 con base de 30 FPS** (salida de 60, 90 y 120 Hz) y **x2 con base de 60 FPS** (salida de 120 Hz).
   - Modo **Auto**, que cambia de modo según los FPS reales.
2. El **limitador de FPS y el control de refresco de FPSLocker**, **sin el bloqueo que impide usar 120 Hz en dock** con cualquier cable o pantalla.
3. El **escalador Mako** para juegos que renderizan por debajo de la resolución de salida, tanto en dock como en portátil.

Es un proyecto de implementación, no de investigación: no hagas pruebas de viabilidad ni informes previos. Lee el código de los repositorios base y ponte a construir.

## Repositorios base (ya clonados en `third_party/`; léelos antes de escribir código)

| Repositorio | Carpeta local | Commit clonado |
|---|---|---|
| lsfg-nx | `third_party/lsfg-nx/` | `766a9a5` (2026-12-03) |
| renut_nx_ultimate_base | `third_party/renut/` | `4618885d` (2026-12-19). Clon parcial `--filter=blob:none`: el historial completo está disponible y git descarga el contenido de commits antiguos cuando se necesita, por ejemplo para las optimizaciones 643 a 648 |
| FPSLocker | `third_party/FPSLocker/` | `adaeb40` (2026-10-29) |
| SaltyNX (fork de masagrator) | `third_party/SaltyNX/` | `eb78f4b` (2026-12-19). El plugin NX-FPS (limitador de FPSLocker) está en `saltysd_core/source/NX-FPS.cpp`, `NX-FPS.h` y `NX-FPS-Common.cpp/.hpp` |

Las rutas de la carpeta del proyecto son largas en Windows: todos los clones tienen `core.longpaths=true`. Usa también `-c core.longpaths=true` con cualquier comando git nuevo.

`third_party/` contiene clones de referencia. Copia a `runtime/`, `overlay/`, `common/`, etc. lo que vayas a usar, o enlázalo desde CMake, y no modifiques los clones directamente.

### 1. lsfg-nx — https://github.com/PalindromicBreadLoaf/lsfg-nx (rama `master`, GPL-3.0). **Esta es la base del proyecto.**
Es un port de Lossless Scaling Frame Generation a Switch, hecho como plugin de SaltyNX. Ya resuelve la parte difícil: engancharse a NVN dentro del juego y ejecutar deko3d sobre la memoria del juego.
- `runtime/plugin/source/`: `nvn_hooks.cpp/.hpp` (enganches del present de NVN), `nvn_api.hpp`, `nv_session.cpp` y `nv_service.c` (sesión nvdrv prestada), `coexistence.cpp` y `shaders/coexistence.comp`, `deferred.cpp` y `deferred_thunk.s`, `observations.cpp`, `report.cpp`, `imports.cpp`, `main.cpp`, `crt0/`, `plugin.specs`, `dynamic_symbols.txt`.
- `runtime/backend/`: `device.cpp`, `borrowed_memory.cpp`, `executor.cpp`, `schedule.cpp`, `layout.cpp`, `binding.cpp`, `cache_load.cpp`.
- `runtime/instrument/presentation.cpp`: instrumentación del present.
- `cmake/patches/deko3d-borrowed-nvmap.patch` es el parche de deko3d para usar nvmap prestado. Los demás archivos de cmake son `LsfgDeko3d.cmake`, `LsfgUam.cmake`, `LsfgSpirvCross.cmake` y `CheckPluginElf.cmake`.
- `common/`: `cache-format`, `cache-store`, `dksh` (uam), `image-graph`, `pe` (lee los recursos de `Lossless.dll`), `prepare`, `translate`, `spirv`, `shader-set`, `profile`, `protocol`.
- `common/protocol/include/lsfg/common/protocol.hpp` define la comunicación entre overlay y plugin:
  - `ControlBlock`, que escribe el overlay;
  - `StatusBlock`, que escribe el plugin y lleva fps reales y presentados, tiempo de generación y estado;
  - `abi_version = 2`;
  - `GenerationMode { off, interpolate_2x }`, que **amplías** con x3, x4 y Auto;
  - `QualityPreset`, `RuntimeState` y `emergency_bypass`.
- `overlay/lsfg-overlay/source/main.cpp`: el overlay actual.
- `apps/prepare`: prepara la caché de shaders a partir de `Lossless.dll`.
- `profiles/<TITLEID>/profile.ini`: perfiles por juego, con secciones `[title]`, `[builds]` y `[presentation]`.
- Rutas en la SD: `/switch/lsfg-nx/Lossless.dll` (la pone el usuario) y `/SaltySD/plugins/lsfg-nx/profiles/<title-id>/profile.ini`.

### 2. renut_nx_ultimate_base — https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base (rama `main`, GPL-3.0). **De aquí salen las optimizaciones de LSFG y Mako.**
Archivos clave:
- `app/src/renut_engine/gpu/backend/lsfg_present.cpp/.h`;
- `app/src/renut_engine/gpu/backend/lsfg_order.h`;
- `app/thirdparty/lsfg-deko3d/`, que es la misma base que lsfg-nx;
- `tools/lsfg_prepare.mjs`;
- `tools/tests/lsfg_order_test.cpp` y `tools/tests/lsfg_gpu_round_test.py`.

### 3. FPSLocker — https://github.com/masagrator/FPSLocker (rama `main`, v3.5.1, GPL-2.0)
- Overlay Tesla. Archivos clave: `source/main.cpp`, `source/Lock.cpp/.hpp`, `source/Modes/`, `source/Utils.hpp`, `source/asmA64.cpp` y `source/asmA32.cpp`, `include/SaltyNX.h`, `include/ipc.h`.
- La parte que corre dentro del juego es el plugin NX-FPS del fork de SaltyNX: https://github.com/masagrator/SaltyNX
- Para 120 Hz en dock con OLED hace falta sys-dock: https://github.com/masagrator/sys-dock

## Optimizaciones de LSFG a portar desde renut (lo más importante del proyecto)

**Hay que portar TODAS, sin excepción.** Antes de empezar, recorre `lsfg_present.cpp`, `lsfg_order.h`, `app/src/renut_engine/gpu/banjo_renut_tuning.cpp` (constantes `kAb*`) y `tools/tests/lsfg_gpu_round_test.py`, y haz un inventario completo en `docs/optimizations.md`. Si encuentras alguna que no esté en esta tabla, pórtala también.

Porta cada una al runtime de lsfg-nx (`runtime/backend` y `runtime/plugin`). Cada una debe tener una opción para activarla o desactivarla, activada por defecto, y debe producir **exactamente los mismos texels** que sin ella. Renut lo comprueba con A/B byte a byte (`renut_lsfg_check`); reproduce esa comprobación.

| Optimización (clave en renut) | Qué hace | Ganancia en renut |
|---|---|---|
| **Ondas de dispatches** (`renut_lsfg_waves`, `lsfg_order.h`) | Ordena los ~100 dispatches de la cadena en ondas según lo que leen y escriben, con una sola barrera entre ondas. Invalida la caché de texturas solo cuando la onda lee algo escrito desde la última invalidación. | De 84 a 41 barreras por frame generado, para cualquier número de frames generados (A/B 640) |
| **Red ligera** (`renut_lsfg_performance` = true) | Usa la red Performance de LSFG. | Por defecto |
| **Flow scale 1/4** (`renut_lsfg_flow` = 4) | Calcula el flujo a 1/4 de resolución (`flow_denominator` 4; también 2 y 1). | Por defecto |
| **Escritura directa** (`renut_lsfg_direct_out`) | La última pasada escribe el frame generado directamente en la imagen que se presenta, sin copia intermedia. | A/B 641 |
| **Frame real desde el historial** (`renut_lsfg_real_from_history`) | El frame real se presenta desde la imagen de historial del generador, sin hacer una segunda copia. | A/B 642 |
| **Escalar en el present** (`renut_lsfg_scale_at_present`) | Si el generador trabaja por debajo de la resolución de pantalla (dock: genera a 1280×720), el frame se escala con un único blit directamente a la imagen del swapchain. | A/B 649 |
| **Dibujar en el historial** (`renut_lsfg_draw_into_history`) | Equivale en NVN a hacer que la textura que presenta el juego **sea** la imagen de historial RGBA8 (o se copie una sola vez en ella), quitando una copia a pantalla completa. | A/B 650 |
| **Dibujar en slot** (`renut_lsfg_draw_into_slot`) | En dock, dos imágenes propias que no se tocan durante dos frames, de las que se presenta el frame real. Elimina la copia a tamaño de pantalla en la cola del juego. | A/B 652 |
| **Copias con blit 2D** (`renut_lsfg_blit_copies`) | Las copias entre imágenes del mismo formato y tamaño usan el blit 2D sin filtrado en lugar del copy engine. | 0,40 ms frente a 0,57 ms a 1280×720 en consola (A/B 653) |
| **Baja latencia** (`renut_lsfg_low_latency`) | Los frames reales los retiene el limitador del juego (aquí, el de FPSLocker al final del swap), no el hilo de presentación. Así no queda ningún frame en cola detrás del que está en pantalla. Solo se aplica mientras el generador está activo. | Ahorra hasta un intervalo completo de latencia |
| **Resolución del generador** (`renut_lsfg_max_height` = 720, `renut_lsfg_height_docked`, `renut_lsfg_height_handheld`) | El generador trabaja a un máximo de N líneas (de 360 a 1080) y luego se escala. | Dock a 720p por defecto |
| **Perfilado** (`renut_lsfg_profile`, `renut_lsfg_profile_passes`) | Registra el tiempo de GPU por partes (copias, cadena, copia del generado, copias del present) y por pasada. | Herramienta |
| **Caché de shaders compartida** (`renut_lsfg_folder`) | Lee primero de `sdmc:/config/lsfg/Cache/Deko3D/{Performance,Quality}` y después de la carpeta propia. Una sola caché para todos los ports y emuladores. | Compatibilidad |

**Microoptimizaciones retiradas en renut (A/B 643 a 648).** Son `renut_lsfg_skip_l2_flush`, `renut_lsfg_one_closing_barrier`, `renut_lsfg_one_flush`, `renut_lsfg_present_light_barrier`, `renut_lsfg_sampler_base_level` y `renut_lsfg_skip_unshown`. En renut se quitaron porque no mejoraban nada en consola, pero dentro de un juego NVN, con la GPU compartida con el juego, el resultado puede ser distinto. Pórtalas también, mídelas con el perfilador y actívalas por defecto solo si mejoran y mantienen el resultado byte a byte. Para encontrar su código, usa el historial de git de renut.

Además:
- **Juegos Vulkan**: lsfg-nx ya distingue NVN y Vulkan (`GraphicsApi`). Para Vulkan, usa como referencia `app/thirdparty/plume/plume_lsfg_bridge.h` de renut: un puente LSFG en el mismo dispositivo que solo es dueño de sus imágenes, pipelines y sincronización, y toma prestado todo lo demás de la aplicación. Aplica ahí las mismas optimizaciones.
- **Hilo de presentación propio**, como en `lsfg_present.cpp`: `Planned()`, `Active()`, `Drain()`, `SubmitFrame()` y `BeforeDraw()`. Vacía la cola (`Drain`) y vuelve a intervalo 1 antes de reconstruir el swapchain, al abrir el HOME o el overlay y en cambios de dock a portátil.
- **Varios frames generados por frame real** (`FrameGen(..., generated_frames)`): renut ya acepta N frames generados. Úsalo para x3 (2 generados) y x4 (3 generados) sobre la cadena optimizada. Recuerda que con ondas siguen siendo 41 barreras, sin importar N.

## Requisitos funcionales

### A. Modos LSFG
| Modo | Base | Salida | Disponible en |
|---|---|---|---|
| Off | — | — | siempre |
| x2 @30 | 30 FPS | 60 Hz | portátil y dock |
| x3 @30 | 30 FPS | 90 Hz | dock |
| x4 @30 | 30 FPS | 120 Hz | dock |
| x2 @60 | 60 FPS | 120 Hz | dock |
| Auto | medida | según la pantalla | siempre |

- En **portátil** solo se ofrece **x2 @30**.
- **Auto, de forma dinámica**:
  - mide los FPS reales con una media móvil de 1 a 2 s;
  - con 55 FPS o más usa **x2 @60**;
  - con 28 FPS o más usa **x4, x3 o x2 @30** según el refresco configurado;
  - si baja de ahí, baja un escalón o apaga LSFG;
  - usa histéresis para no oscilar y cambia de modo sin parpadeos (vaciando y reiniciando el historial).
- **Fijar la base**: el limitador de FPSLocker fija 30 o 60 FPS mientras LSFG esté activo (baja latencia, ver tabla).
- **Refresco coordinado**: refresco de salida = base × multiplicador, aplicado con el *Display Sync* de FPSLocker. Restáuralo al salir del juego, en el HOME y al volver de la suspensión.
- **Opciones del overlay**:
  - preset Performance o Quality;
  - flow scale (1, 2 o 4);
  - resolución del generador en dock y en portátil;
  - baja latencia;
  - cada optimización de la tabla (todas activadas por defecto);
  - `max_generation_time_us`;
  - `emergency_bypass`;
  - indicador en pantalla de FPS reales, FPS presentados y tiempo de generación (desde `StatusBlock`).
- **Perfiles por juego**: amplía `profiles/<TITLEID>/profile.ini` con modo, preset, flow, alturas y Mako. Quita la limitación de lsfg-nx a dos juegos: el plugin se carga en cualquier título y el usuario lo activa por juego.

### B. Mako upscaler, aplicado con el mismo método que lsfg-nx
Mako debe entrar en los juegos **por el mismo camino que LSFG en lsfg-nx**, y funcionar también **con LSFG apagado**:
- **Mismo enganche**: los hooks del present NVN de `runtime/plugin/source/nvn_hooks.cpp`. Mako se ejecuta en el momento del present, antes de que la textura del juego llegue a la ventana.
- **Mismo dispositivo y memoria**: el `device.cpp` de deko3d sobre la sesión nvdrv prestada (`nv_session.cpp`, `borrowed_memory.cpp`, `deko3d-borrowed-nvmap.patch`) y el mismo `executor.cpp`. Mako es una pasada más que el executor programa.
- **Shader de cómputo**: el executor de lsfg-nx trabaja con compute, igual que `coexistence.comp`, y el MAKO original (`spatial_scaling.comp`, https://github.com/eugeniosegala/MAKO, GPL-3.0-or-later) ya es un compute shader. Pásalo a compute con todas las optimizaciones de la versión de renut (`app/src/renut_engine/gpu/shaders/host/ui_upscale_mako_fp16_ps.deko3d.glsl` y `ui_upscale_mako_fast_ps.deko3d.glsl`):
  - **8 muestras en lugar de 9** (la central se calcula a partir de los 4 texels que ya se cargan);
  - **FP16 empaquetado** (`TEXS.F16` mediante el parche 19 de uam: 292 instrucciones y 48 registros, frente a 316 y 72);
  - **salida temprana en zonas planas** (`renut_mako_flat`), al estilo de `renut_fsr_flat`;
  - **textura enlazada** con las formas cortas `TEXS`/`TLDS`, en lugar de accesos bindless.
- **Compilación**: con uam, el mismo `common/dksh` (`compile_uam.cpp`) de lsfg-nx. A diferencia de la caché de LSFG, estos shaders son GPL y se pueden incluir compilados en el plugin.
- **Parámetros**: nitidez de 0 a 1 (`renut_mako_sharpness`), umbral flat (`renut_mako_flat`) y FP16 o FP32 (`renut_mako_fp16`). Valida la aritmética con un port de `tools/tests/mako_upscale_test.py`.
- **Detección**: obtén la resolución de render real del juego enganchando `nvnWindowSetCrop` o mirando el tamaño de la textura de ventana, y compárala con la salida (1280×720 en portátil, 1920×1080 en dock). Aplica Mako si el render es menor.
- **Origen y destino**: no se puede leer y escribir la misma textura. Usa el rectángulo de crop del juego como origen y escribe la ventana completa, de una de estas formas:
  - presentando desde imágenes propias del plugin (como hace el hilo de presentación de LSFG);
  - o copiando el crop a una imagen temporal con el blit 2D (`renut_lsfg_blit_copies`) y escribiendo Mako sobre la textura del juego.
  - Elige la más barata midiendo. Al terminar, ajusta el crop presentado a la ventana completa.
- **Con LSFG activo**, intégralo en la misma cadena para no añadir copias:
  - Mako escribe directamente en la imagen de historial del generador (como `draw_into_history`);
  - o Mako sustituye al blit de `scale_at_present`, de modo que el escalado final al swapchain lo hace Mako.
  - Elige la combinación más barata midiendo con el perfilador.
- **Alternativas**: FSR1 (`fsr_easu_ps`, `fsr_rcas_ps`, `ffx_fsr1.h`) y bilineal, portados de la misma forma.
- **Opciones**: **Auto / Siempre / Off**, nitidez, umbral flat y filtro, con perfiles separados para dock y portátil que se aplican solos al cambiar de modo. Añade los campos de Mako a `ControlBlock`, y a `StatusBlock` la resolución de origen detectada y el tiempo de GPU de Mako.

### C. Desbloqueo de 120 Hz en dock
- Quita del código de FPSLocker todas las restricciones:
  - la condición "max ≥ 70 Hz" del *Display overclock wizard*;
  - la lista fija de `Allowed refresh rates`;
  - las comprobaciones de `myDP link rate` (HBR/HBR2) y del modo máximo reportado por EDID;
  - el límite de la tabla de FPS objetivo.
- Permite elegir 90, 100 y 120 Hz con cualquier cable o pantalla.
- Mantén la cuenta atrás de 10 s con vuelta automática al modo anterior que ya tiene el wizard.
- Detecta sys-dock en OLED y muéstralo como estado.

## Requisitos técnicos
- Toolchain del sistema de compilación de lsfg-nx: CMake, devkitA64, libnx, deko3d con el parche de nvmap prestado, uam y SPIRV-Cross.
- Para la interfaz, libultrahand/libtesla. Fusiona el overlay de FPSLocker con `overlay/lsfg-overlay` en un solo `lsfg switch.ovl`.
- Fusiona el limitador y la lógica de refresco de NX-FPS/FPSLocker en el plugin, o coordínalos a través de la memoria compartida de SaltyNX. Sube `protocol::abi_version`.
- Estructura:
  ```
  lsfg-switch/
    runtime/        # plugin SaltyNX (base lsfg-nx) + optimizaciones de renut + Mako
    overlay/        # lsfg switch.ovl (FPSLocker + lsfg-overlay)
    common/         # de lsfg-nx (protocol ampliado)
    shaders/        # mako / fsr (uam)
    apps/prepare/   # caché de shaders desde el Lossless.dll del usuario
    profiles/
    tests/          # tests de lsfg-nx + port de lsfg_order_test
    dist/           # layout de SD
    docs/
  ```
- No incluyas `Lossless.dll` ni su caché en el repo ni en las releases. El usuario la genera con `apps/prepare` o `tools/lsfg_prepare.mjs`.
- Licencias:
  - lsfg-nx, renut, lsfg-deko3d y MAKO son GPL-3.0(-or-later), y el proyecto se publica bajo GPL-3.0.
  - **El autor de FPSLocker (masagrator) ha dado permiso** para usar el limitador de frames y el desbloqueo de 120 Hz en este proyecto. Déjalo escrito en `THIRD_PARTY_NOTICES.md` y en el README, con el crédito a FPSLocker y a SaltyNX.
  - Mantén las cabeceras SPDX (`scripts/check-license-headers.sh`) y los créditos de PalindromicBreadLoaf (lsfg-nx y lsfg-deko3d), renut/ChanseyIsTheBest, NaGaa95 (Cemu-nx), lemasterxar5 (baja latencia) y eugeniosegala (MAKO).

## Orden de trabajo
1. Compila lsfg-nx tal cual y haz que genere x2 en un juego.
2. Haz el inventario completo en `docs/optimizations.md` y porta **todas** las optimizaciones, una por una. Cada una con su A/B byte a byte y su medición con el perfilador. Empieza por ondas, blit 2D, escritura directa y frame real desde el historial; después las demás y, al final, las microoptimizaciones 643 a 648.
3. Añade x3, x4, x2 @60 y Auto, ampliando `GenerationMode`.
4. Integra el limitador y el refresco de FPSLocker, con baja latencia y Display Sync, y el desbloqueo de 120 Hz.
5. Integra Mako por el mismo camino que lsfg-nx: primero solo (con LSFG apagado), después dentro de la cadena de LSFG.
6. Completa el overlay Ultrahand, los perfiles y un `README.md` en español con instalación y tabla de compatibilidad.

## Criterios de aceptación
- Compila sin warnings nuevos. Pasan los tests de lsfg-nx y el port de `lsfg_order_test`.
- Cada optimización, al activarla, da el mismo resultado byte a byte que sin ella. Documenta en `docs/perf.md` la mejora en ms de GPU de cada una.
- A 30 FPS en dock con 120 Hz: x2, x3 y x4 dan 60, 90 y 120 Hz medidos con el frameskip tester. Con base de 60, x2 da 120 Hz.
- En portátil, x2 @30 da 60 Hz. Al salir del dock, el modo baja solo a x2 @30.
- Todas las optimizaciones del inventario están portadas, sin ninguna pendiente.
- Mako funciona en juegos NVN con LSFG apagado y encendido, y se activa solo cuando el render es menor que la salida. El port de `mako_upscale_test.py` pasa y su coste en GPU está documentado.
- El desbloqueo permite elegir 120 Hz con cualquier cable y vuelve al modo anterior en 10 s si no se confirma.
- No hay cuelgues al abrir y cerrar el HOME, al suspender o al cerrar el juego.

## Reglas
- Lee el código real antes de suponer nombres de funciones o rutas.
- Haz commits pequeños, uno por optimización o funcionalidad, y mantén `docs/progress.md` al día.
