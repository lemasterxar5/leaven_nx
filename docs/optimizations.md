# Inventario de optimizaciones de LSFG (renut → lsfg switch)

Fuente: `third_party/renut` en `4618885d`. Archivos recorridos:

- `app/src/renut_engine/gpu/backend/lsfg_present.cpp` (1671 líneas) y `lsfg_present.h`
- `app/src/renut_engine/gpu/backend/lsfg_order.h`
- `app/src/renut_engine/gpu/banjo_renut_tuning.cpp` (nombres de los A/B 640-653, líneas 1767-1774; no hay
  constantes `kAb*` de LSFG ahí: están en `lsfg_present.cpp`, `kAbWaves` … `kAbBlitCopies`)
- `tools/tests/lsfg_gpu_round_test.py`, `tools/tests/lsfg_order_test.cpp`
- historial: commits `16a656e8` (port 902, A/B 640-650), `f0d4fb1a` (port 903, A/B 652-653),
  `8f48c3d5` (port 904-905, alturas por modo), `4e9d85c2` (port 750, baja latencia en 30 x2),
  `7b347fc3` (port 742, baja latencia), `1b8b23c8`/`a1c2aec3` (ports 732-733, caché compartida)

Estado: **portada** = código en este repo; **verificada en PC** = test de host que pasa;
**consola** = medido en hardware (pendiente en todas: no hay consola en este entorno, ver `docs/perf.md`).

## Tabla principal

| # | Clave renut | A/B | Qué hace | Dónde va en lsfg switch | Opción (`ControlBlock.optimizations`) | Estado |
|---|---|---|---|---|---|---|
| 1 | `renut_lsfg_waves` | 640 | Ondas de dispatches según lecturas/escrituras; una barrera entre ondas; invalida la caché de texturas solo si la onda muestrea algo escrito desde la última invalidación. 84 → 41 barreras por frame generado. | `runtime/backend/include/lsfg/backend/order.hpp`, `Executor::record_chain` | `opt_waves` | portada, verificada en PC |
| 2 | `renut_lsfg_performance` | — | Red Performance de LSFG. | `graph::Config::performance` (preset) | `QualityPreset` | portada |
| 3 | `renut_lsfg_flow` | — | Flujo a 1/N (`flow_denominator` 1, 2, 4). | `graph::Config::flow_denominator` | `flow_denominator` | portada |
| 4 | `renut_lsfg_direct_out` | 641 | La última pasada escribe el generado en la imagen que se presenta (descriptor extra, `SetOutputs`). Solo con un generado por frame en renut; aquí, un descriptor por generado. | `runtime/plugin/source/framegen/frame_gen.cpp` | `opt_direct_out` | portada |
| 5 | `renut_lsfg_real_from_history` | 642 | El frame real se presenta desde la imagen de historial, sin segunda copia. | `framegen/presenter.cpp` | `opt_real_from_history` | portada |
| 6 | `renut_lsfg_scale_at_present` | 649 | Generador por debajo de la salida: el blit del present escala directo al swapchain. | `framegen/presenter.cpp` | `opt_scale_at_present` | portada |
| 7 | `renut_lsfg_draw_into_history` | 650 | La imagen que pinta el juego **es** el historial (en NVN: la textura de ventana se usa como historial o se copia una sola vez). Requiere 5. | `framegen/presenter.cpp` | `opt_draw_into_history` | portada |
| 8 | `renut_lsfg_draw_into_slot` | 652 | Dock: dos imágenes propias que no se tocan durante dos frames; el real se presenta desde ahí. | `framegen/presenter.cpp` | `opt_draw_into_slot` | portada |
| 9 | `renut_lsfg_blit_copies` | 653 | Copias mismo formato/tamaño con el blit 2D sin filtro en lugar del copy engine (0,40 vs 0,57 ms a 720p). | `framegen/gpu_ops.cpp` | `opt_blit_copies` | portada |
| 10 | `renut_lsfg_low_latency` | — | El limitador del juego (FPSLocker al final del swap) retiene los reales a la base; solo con el generador activo. | `framegen/presenter.cpp` + `limiter/` | `low_latency` | portada |
| 11 | `renut_lsfg_max_height`, `_height_docked`, `_height_handheld` | — | Generador a N líneas como máximo (360-1080), ancho par proporcional; 0 = `max_height`. | `framegen/generator_size.hpp` | `height_docked`, `height_handheld` | portada, verificada en PC |
| 12 | `renut_lsfg_profile`, `renut_lsfg_profile_passes` | — | Timestamps de GPU por parte (copias, cadena, salida, copias del present) y por pasada (barrera + timestamp tras cada dispatch). | `framegen/profiler.cpp` | `profile_period_s`, `opt_profile_passes` | portada |
| 13 | `renut_lsfg_folder` | — | Caché en `sdmc:/config/lsfg/Cache/Deko3D/{Performance,Quality}` primero y luego la carpeta propia. | `framegen/cache_dirs.hpp` | — (ruta fija + respaldo) | portada, verificada en PC |
| 14 | `renut_lsfg_check` | — | Corre la cadena dos veces (con y sin las opciones) y compara byte a byte el generado y el real presentado. | `framegen/check.cpp` | `check_period_s` | portada |

## Microoptimizaciones retiradas en renut (A/B 643-648)

Su código **no está en el historial de git de renut**: se probaron en el árbol de trabajo del port 902 y se quitaron
antes del commit `16a656e8` ("Six smaller cuts … measured nothing and were taken out at the user's word"; changelog
línea 1256, `docs/ultimate-fixes.md` fila 902; `lsfg_gpu_round_test.py` línea 33 comprueba que ya no existen). Aquí se
reconstruyen a partir de esas descripciones. Todas quedan **desactivadas por defecto** hasta medirlas en consola: la
regla del proyecto es activarlas solo si mejoran y mantienen el byte a byte.

| A/B | Clave | Descripción en renut | Reconstrucción | Por defecto |
|---|---|---|---|---|
| 643 | `renut_lsfg_skip_l2_flush` | "L2 flush" | La barrera inicial del frame sin `DkInvalidateFlags_L2Cache` (el real llega por blit en la misma cola). | off |
| 644 | `renut_lsfg_one_closing_barrier` | "one closing barrier" | `End()` y la barrera tras la salida fusionadas en una sola. | off |
| 645 | `renut_lsfg_one_flush` | "one flush" | Un único `dkQueueFlush` por frame real (cadena + copias del present). | off |
| 646 | `renut_lsfg_present_light_barrier` | "a lighter present barrier" | La barrera previa a la copia del present como `DkBarrier_Primitives` sin invalidar descriptores. | off |
| 647 | `renut_lsfg_sampler_base_level` | "samplers without mip filtering" | Samplers con `DkMipFilter_None` (las imágenes de la cadena tienen un solo nivel). | off |
| 648 | `renut_lsfg_skip_unshown` | "the last pass skipped while unshown" | Si el generado no se va a presentar (warm-up, HOME, overlay), se omiten las pasadas de la última etapa. | off |

## Encontradas en renut fuera de la tabla del prompt (también portadas)

| Clave / mecanismo | Qué hace | Dónde |
|---|---|---|
| Ritmo bajo 30 FPS (`step_ns`) | Con menos de 30 reales, espera a su parte del intervalo real antes del siguiente present, para repartir los frames por igual. | `framegen/pacing.hpp` (verificada en PC) |
| Reinicio por hueco | Un hueco ≥ 250 ms entre reales reinicia el historial; EMA del intervalo real 0,85/0,15 con tope de 100 ms. | `framegen/pacing.hpp` (verificada en PC) |
| Swap sin compresión | renut no genera si el swapchain tiene compresión HW (cuelgue del port 750). En NVN se comprueba `storage_class`/flags de la textura de ventana. | `framegen/presenter.cpp` |
| Comprobación de scratch | Se rechaza una caché cuyos shaders pidan > 64 KiB de scratch por warp. | `framegen/frame_gen.cpp` |
| Memoria de comandos por porciones | 4 porciones de 256 KiB con fence propio, una por present. | `framegen/frame_gen.cpp` |
| `Drain()` | Antes de reconstruir el swapchain, HOME, overlay o cambio dock/portátil: cola vacía, intervalo 1, historial reiniciado. | `framegen/presenter.cpp` |
| Intervalo del generado | `clamp(step / refresco, 1, 4)`. | `framegen/pacing.hpp` |
