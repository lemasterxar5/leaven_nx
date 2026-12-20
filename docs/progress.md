# Progreso

Leyenda: [x] hecho y verificado en PC · [~] código escrito, falta verificar en consola · [ ] pendiente

## Entorno
- [x] Repositorios base clonados en `third_party/` (ignorados por git)
- [x] Compilación de PC: clang (llvm-mingw) + CMake/Ninja nativos. `cache_store` portable a Windows.
- [x] Compilación de Switch: CMake de msys2 de devkitPro. Se instalaron `bison`, `flex` y `python-mako` en ese msys2;
      su `python3` es 3.12 y `python-mako` se instala para 3.14, así que hace falta
      `PYTHONPATH=/usr/lib/python3.14/site-packages` al configurar y compilar.
- [x] La ruta con espacio ("lsfg switch") rompía bison (uam) y el `-specs` del plugin: corregido en CMake.

## Fase 1: lsfg-nx tal cual
- [x] lsfg-nx `766a9a5` importado como base (commit `4dd1c8e`).
- [x] Compila sin warnings para PC y Switch (plugin, overlay, prepare.nro, test-pattern.nro, paquete SD).
- [x] Pasan los 8 tests de lsfg-nx.
- [ ] Generar x2 en un juego. **lsfg-nx no genera frames en este commit** (su `packaging/README.txt`: "Nothing in
      this package generates frames yet"): sus hooks solo observan el present, y la cadena solo corre en la app
      independiente `test-pattern`. El camino de present con generación lo escribe este proyecto (fase 2-3).

## Fase 2: optimizaciones de renut (`docs/optimizations.md`)
- [x] Inventario completo, incluidas las 6 retiradas (643-648, sin código en el historial de renut) y 7 mecanismos
      que no estaban en la tabla del prompt.
- [x] Ondas de dispatches (`lsfg::backend::order`, `Executor::record_steps`). Port de `lsfg_order_test`:
      84 → 41 barreras (x2), 141 → 41 (x3), 198 → 41 (x4), las dos redes, flow 1/1, 1/2 y 1/4.
- [ ] Resto de optimizaciones en el camino de present (escritura directa, real desde historial, escalar en el present,
      dibujar en historial/slot, blit 2D, baja latencia, perfilador, comprobación byte a byte).
- [ ] Microoptimizaciones 643-648 (desactivadas por defecto hasta medirlas).

## Fase 3: modos
- [x] Protocolo 3: `GenerationMode` con x3, x4, x2 @60 y Auto; opciones de optimizaciones, flow, alturas, baja
      latencia, refresco, limitador y Mako en `ControlBlock`; estado ampliado en `StatusBlock`.
- [x] `lsfg::policy`: disponibilidad por modo de consola, bajada automática al desacoplar, refresco = base ×
      multiplicador, Auto con media de 1,5 s, permanencia de 1 s e histéresis, tamaño del generador y ritmo de renut.
      Tests: `lsfg_policy_tests`.

## Fase 4: FPSLocker
- [ ] Limitador y Display Sync en el plugin; desbloqueo de 120 Hz en el overlay.

## Fase 5: Mako
- [ ] Shader de cómputo (8 muestras, FP16, salida temprana en zonas planas), test aritmético, integración.

## Fase 6: overlay, perfiles, README
- [ ] Overlay Ultrahand fusionado, perfiles ampliados, README en español, THIRD_PARTY_NOTICES.md.
