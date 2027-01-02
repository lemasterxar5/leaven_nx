# Inventario de optimizaciones de LSFG (renut → leaven_nx)

Fuente: `third_party/renut` en `4618885d`. Archivos recorridos:

- `app/src/renut_engine/gpu/backend/lsfg_present.cpp` (1671 líneas) y `lsfg_present.h`
- `app/src/renut_engine/gpu/backend/lsfg_order.h`
- `app/src/renut_engine/gpu/banjo_renut_tuning.cpp` (nombres de los A/B 640-653, líneas 1767-1774; no hay
  constantes `kAb*` de LSFG ahí: están en `lsfg_present.cpp`, `kAbWaves` … `kAbBlitCopies`)
- `tools/tests/lsfg_gpu_round_test.py`, `tools/tests/lsfg_order_test.cpp`
- historial: commits `16a656e8` (port 902, A/B 640-650), `f0d4fb1a` (port 903, A/B 652-653),
  `8f48c3d5` (port 904-905, alturas por modo), `4e9d85c2` (port 750, baja latencia en 30 x2),
  `7b347fc3` (port 742, baja latencia), `1b8b23c8`/`a1c2aec3` (ports 732-733, caché compartida)

Estado: **activa** = código en el camino de present de este repo; **inherente** = el diseño de leaven_nx ya no
hace el trabajo que la optimización quitaba (se conserva el bit para el A/B, sin efecto); **pendiente** = aún sin
código. Nada está medido en consola todavía (no hay consola en este entorno; método en `docs/perf.md`).

### Por qué algunas son inherentes

renut presenta desde sus propias imágenes de swapchain de deko3d. En NVN la ventana es del juego y su pool suele ser
`CPU_NO_ACCESS | COMPRESSIBLE` (0xa1 en Paper Mario), así que deko3d no puede leerla con su propio mapeo sin las
comptags del juego. leaven_nx usa un **puente NVN** (`runtime/plugin/source/framegen/nvn_bridge.cpp`): el NVN del
juego copia la textura de ventana a imágenes RGBA8 lineales en memoria propia que deko3d también mapea, y las salidas de
vuelta. El frame real se presenta **en su propia textura**, sin copia: eso cubre lo que quitaban 641, 642 y 652.

## Tabla principal

| # | Clave renut | A/B | Qué hace | Dónde en leaven_nx | Opción | Estado |
|---|---|---|---|---|---|---|
| 1 | `renut_lsfg_waves` | 640 | Ondas de dispatches; una barrera entre ondas; invalida texturas solo si la onda lee algo escrito. 84 → 41 barreras (x2), 141 → 41 (x3), 198 → 41 (x4). | `runtime/backend/src/order.cpp`, `FrameGen::dispatches` | `opt_waves` | activa, igualdad de resultado verificada en PC (`lsfg_order_tests`) |
| 2 | `renut_lsfg_performance` | — | Red Performance de LSFG. | `graph::Config::performance` | `preset` | activa |
| 3 | `renut_lsfg_flow` | — | Flujo a 1/N (1, 2, 4). | `graph::Config::flow_denominator` | `flow_denominator` | activa |
| 4 | `renut_lsfg_direct_out` | 641 | La última pasada escribe en la imagen que se presenta. | `FrameGen::set_outputs` (un descriptor por slot y generado) | `opt_direct_out` | inherente: las salidas del puente son lineales y no admiten load/store; el generado se dibuja escalado en una sola pasada |
| 5 | `renut_lsfg_real_from_history` | 642 | El real se presenta desde el historial, sin segunda copia. | — | `opt_real_from_history` | inherente: el real se presenta en su textura |
| 6 | `renut_lsfg_scale_at_present` | 649 | El blit del present escala directo al swapchain. | `run_frame`: generado → salida a tamaño de ventana en un draw/blit | `opt_scale_at_present` | inherente |
| 7 | `renut_lsfg_draw_into_history` | 650 | Lo que pinta el juego es el historial. | `presenter.cpp`: la copia NVN escribe directamente en el historial de la fase (`FrameGen::set_history` sobre las dos capturas) cuando no hay escala ni Mako | `opt_draw_into_history` | activa |
| 8 | `renut_lsfg_draw_into_slot` | 652 | El real se presenta desde imágenes propias. | — | `opt_draw_into_slot` | inherente |
| 9 | `renut_lsfg_blit_copies` | 653 | Copias con el blit 2D en lugar del copy engine/3D. | `Gpu::blit` en `run_frame` | `opt_blit_copies` | activa |
| 10 | `renut_lsfg_low_latency` | — | El limitador retiene los reales a la base. | En leaven_nx, por debajo de 30 reales con la cola de la ventana llena: la presentación del juego vuelve cuando su par sale en pantalla, y el cuadro se termina en su propia presentación si hay tiempo (`policy::SteadyRelease`, `hold_release` en `presenter.cpp`) | `low_latency` | activa, sin probar en la consola |
| 11 | alturas | — | Generador a N líneas (360-1080), ancho par proporcional. Sin elegir: 512 en dock y 360 en portátil. | `lsfg::policy::generator_extent` | `height_docked`, `height_handheld`, `max_height` | activa, verificada en PC |
| 12 | `renut_lsfg_profile`, `_profile_passes` | — | Timestamps de GPU por parte y por pasada. | `Gpu::timestamp` (cadena y Mako, al estado); por pasada: `FrameGen::set_pass_mark` | `opt_profile_passes`, `profile_period_s` | parcial: tiempos de cadena y Mako publicados; el volcado por pasada está pendiente |
| 13 | `renut_lsfg_folder` | — | Caché compartida primero y luego la propia. | `FrameGen::create` (más los directorios por clave de la app prepare) | — | activa, rutas verificadas en PC |
| 14 | `renut_lsfg_check` | — | La cadena dos veces, con y sin opciones, comparando byte a byte. | — | `check_period_s` | **pendiente**: hace falta la GPU; ver `docs/perf.md` |

## Microoptimizaciones retiradas en renut (A/B 643-648)

Su código **no está en el historial de git de renut**: se probaron en el árbol de trabajo del port 902 y se quitaron
antes del commit `16a656e8` ("Six smaller cuts … measured nothing and were taken out at the user's word"; changelog
línea 1256, `docs/ultimate-fixes.md` fila 902; `lsfg_gpu_round_test.py` línea 33 comprueba que ya no existen). Aquí se
reconstruyen a partir de esas descripciones. Todas quedan **desactivadas por defecto** hasta medirlas en consola: la
regla del proyecto es activarlas solo si mejoran y mantienen el byte a byte.

| A/B | Clave | Descripción en renut | Reconstrucción | Por defecto |
|---|---|---|---|---|
| 643 | `renut_lsfg_skip_l2_flush` | "L2 flush" | `FrameGen::begin` sin `DkInvalidateFlags_L2Cache`, y la barrera final de la lista tampoco (deko3d invalida la L2 al empezar cada envío y la valla la limpia). | siempre (docs/optimizaciones-gpu.md) |
| 644 | `renut_lsfg_one_closing_barrier` | "one closing barrier" | Sin barrera de cierre de la cadena cuando no se dibuja nada después; la cierra la última de la lista. | siempre (docs/optimizaciones-gpu.md) |
| 645 | `renut_lsfg_one_flush` | "one flush" | Un único envío y flush por frame real: es lo que ya hace `run_frame` (inherente). | off |
| 646 | `renut_lsfg_present_light_barrier` | "a lighter present barrier" | La barrera previa a las presentaciones como `DkBarrier_Primitives` sin invalidar descriptores; las presentaciones muestrean desde las tablas de la cadena. | siempre (docs/optimizaciones-gpu.md) |
| 647 | `renut_lsfg_sampler_base_level` | "samplers without mip filtering" | Samplers con `DkMipFilter_None` (las imágenes de la cadena tienen un solo nivel). | off |
| 648 | `renut_lsfg_skip_unshown` | "the last pass skipped while unshown" | Si el generado no se va a presentar (calentamiento, bypass), solo el prepass, en sus propias olas, cuando el grafo demuestra que deja lo mismo a los frames siguientes. | siempre (docs/optimizaciones-gpu.md) |

## Encontradas en renut fuera de la tabla del prompt

| Mecanismo | Qué hace | Dónde | Estado |
|---|---|---|---|
| Ritmo bajo 30 FPS (`step_ns`) | Reparte los frames por igual con menos de 30 reales. | `lsfg::policy::Pacing` | verificada en PC; en NVN el ritmo lo da NX-FPS |
| Reinicio por hueco | Un hueco ≥ 250 ms reinicia el historial (en renut la comprobación era código muerto: comparaba el valor ya recortado). | `lsfg::policy::Pacing` | verificada en PC |
| Swap sin compresión | renut no generaba con compresión HW en el swap (cuelgue del port 750). | el puente NVN: el juego copia, deko3d nunca toca la ventana | inherente |
| Scratch ≤ 64 KiB | Rechaza cachés cuyos shaders pidan más scratch por warp que la cola. | `FrameGen::create` | activa |
| Memoria de comandos por porciones | 4 porciones de 256 KiB con fence propio. | `Gpu::begin/submit` | activa |
| `Drain()` | Antes de reconstruir el swapchain, HOME, cambio dock/portátil o de modo. | `framegen::drain`, `deactivate` | activa |
| Intervalo del generado | `clamp(step / refresco, 1, 4)`. | `lsfg::policy::Pacing::interval_for`; el present usa intervalo 1 con refresco = base × mult. | verificada en PC |

## Novedades de renut del 20 al 29 de diciembre (`4618885d` a `4ed568fb`)

Revisado el 2026-12-29 en un clon aparte; `third_party/renut` sigue en `4618885d`. Portados el mismo
día 1210, 1211 y 1112, encendidos de fábrica a petición del usuario (`docs/optimizaciones-gpu.md`, «La forma ligera de
LSFG»).

| Port | Qué hace | Aquí |
|---|---|---|
| 1210 | Forma ligera de LSFG (`lsfg_light.h`): sin `generate`, sin los `delta` y sin los primeros pasos de `alpha` y `gamma`; el generado se dibuja con un shader desde los dos reales y el campo de movimiento. Cambia la imagen: bordes de lo que se mueve delante de algo | **portada** (`opt_light`), con un paso menos fuera que renut |
| 1211 | La lista de la cadena se graba una vez por fase y se llama (`dkCmdBufCallList`). Idéntica | **portada** (`opt_recorded`); aquí grabar y enviar cuesta unos 0,2 ms de CPU por cuadro (comparando los volcados 13 y 15) |
| 1112 | Flujo en fracción (36 % a 360 líneas, 27 % a 480) donde 1/4 no cabe | **portado** (`policy::flow_fraction`): con 1/4 ya se puede bajar de 512 líneas |
| 1119, 1120 | Lossless.dll 3.3.0 y posteriores, que solo traen DXBC | falta: `shader_set.cpp` solo acepta SPIR-V. Útil si se cambia de DLL |
| 1200 | Fuga de los trozos de control de deko3d | ya estaba (2026-12-21) |
| 2006 | Reinicio tras un hueco | ya estaba. Su modo dinámico genera hasta 3 por real: descartado, solo x2 |
| 1213, 1215 | Pausa sin memoria; sitio en la resolución dinámica | dependen de su motor |

La forma ligera tal como la hace renut, con su `MakePlan` sobre nuestro grafo (lo acepta en las dos redes y los tres flujos) a 1280x720:

| Flujo | Pases | Barreras | Texels calculados | Leído | Escrito |
|---|---|---|---|---|---|
| 1/4 | 100 a 33 | 41 a 20 | 1,12 a 0,15 M | 11,8 a 4,2 MB | 4,4 a 0,6 MB |
| 1/2 | 100 a 42 | 41 a 25 | 1,70 a 0,59 M | 15,4 a 6,3 MB | 7,2 a 2,4 MB |
| 1/1 | 100 a 51 | 41 a 30 | 4,04 a 2,36 M | 30,0 a 14,9 MB | 18,2 a 9,7 MB |

(Red Performance, sin contar el dibujo final.) La imagen generada, 3,5 MB a 720 líneas, sobraría. renut midió en su
consola 4,94 a 2,30 ms por cuadro real. Aquí no se ha medido. Suponiendo la misma proporción (3,1 a 1,45 ms), el
simulador da 52,9 a 57,9 reales con 14 ms de dibujo y 7 de CPU, y en Sonic Colors 44,1 a 52,5 con 15 ms de CPU. Pero
ahí el juego se adelanta a su dibujo 5,2 ms en vez de 3,2, que es lo que rompía los vértices: así, en ese juego
no es segura. La versión portada lleva un tope para eso.

## Novedades de renut del 30 y 31 de diciembre (`4ed568fb` a `d3cc119d`)

Revisado el 2027-01-01 en el mismo clon aparte. **Nada portado todavía.**

| Port | Qué hace | Aquí |
|---|---|---|
| 1119, 1120 (de antes) | `lsfg_dxbc.cpp`: pasa a SPIR-V los shaders de una `Lossless.dll` 3.3.0 o posterior. GPL-3.0-or-later | **la más útil**: es la versión pública de Steam y la app la rechaza. Iría antes de `shaders::identify`, en `common/prepare`. renut lo probó en PC con una DLL con el SPIR-V borrado (50 de 50, a un escalón de 8 bits como mucho); sin una 3.3 de verdad ni consola. Aquí sin probar: no hay DLL en este PC |
| 2281, 2283 | El HUD, los menús y las letras no se generan: se toma la imagen antes de que el juego dibuje su 2D y se pone encima del generado. 0,98 ms de GPU en su consola | no como lo hacen: miran cada dibujo del juego y su shader, y el plugin solo ve la imagen acabada. Alternativa propia, abajo |
| 2282 | Vídeos, menús y cargas se enseñan sin generar | no: también sale de mirar los dibujos |
| 2284 | La lista de comandos se reescribía antes de que la GPU la leyera | ya estaba: `Gpu::begin` espera a la valla de su trozo |
| 2591 | Fuga al destruir listas de comandos | ya estaba: el parche de `cmake/LsfgDeko3d.cmake` |
| 2338, 2339 | SMAA busca los dos extremos de un borde a la vez; sale antes donde no hay bordes | no toca: `smaa.comp` busca en bits, 32 píxeles de una vez. El 2339 no ganó nada en su consola |
| 2167 | Mako lee sus cuatro texels con `textureGather`: 279 instrucciones por 291 | posible en `mako_at.glsl`; muy poca ganancia |
| 2366, 2180, 2361, 2257 | Ritmo, contador, carpeta de la caché y empaquetado de su programa | son de su motor |

### Dejar quietos los píxeles que no cambian (probado en PC, no está en el plugin)

Donde los dos reales muestran lo mismo en un píxel y sus cuatro vecinos, el generado enseña eso. Aplicado a 28 cuadros generados de vídeos del
usuario con una forma casi igual a `opt_agree`, contra el cuadro real de en medio. «Rotos»: píxeles de dibujos quietos (bordes de letras e iconos) que se
apartan más de 24 de 255. En los 22 con algo quieto:

| Regla | Rotos | PSNR de todo el cuadro |
|---|---|---|
| como ahora | 2,61 % | |
| iguales a 3 de 255, con vecinos | 1,08 % | -0,04 dB de media, -0,76 el peor |
| iguales a 6 de 255, con vecinos | 0,41 % | -0,08 dB de media, -1,07 el peor |

Así no sirve: deja manchas de borde duro en escenas oscuras y no arregla las letras sobre un fondo transparente. Haría falta pesar en vez de
elegir, y solo donde los dos reales no coinciden a lo largo del movimiento. Los vídeos están comprimidos, así que en la consola la igualdad sería más fiable.
Sin medir lo que costaría.
