# lsfg switch

Generación de frames de Lossless Scaling (LSFG), limitador y control de refresco de FPSLocker y escalador Mako para
juegos NVN de Nintendo Switch, en un plugin de SaltyNX y un único overlay, `lsfg switch.ovl`.

> **Estado: sin probar en consola.** Todo compila sin warnings y los tests de PC pasan, pero nada de esto se ha
> ejecutado todavía en una Switch. Lee «Qué está verificado» antes de usarlo.

## Qué hace

- **LSFG**: x2 @30 (60 Hz), x3 @30 (90 Hz), x4 @30 (120 Hz), x2 @60 (120 Hz) y Auto. En portátil solo x2 @30; al
  sacar la consola del dock el modo baja solo a x2 @30. Auto mide los FPS reales con una media móvil, usa histéresis y
  cambia de modo vaciando y reiniciando el historial.
- **Refresco coordinado**: refresco = base × multiplicador, con el limitador de FPSLocker fijando la base (baja
  latencia) y su Display Sync. Se restaura al salir, en el HOME y al volver de la suspensión.
- **Sin bloqueo de 120 Hz en dock**: el overlay deja elegir 90, 100 y 120 Hz con cualquier cable; si no confirmas,
  vuelve al modo anterior a los 10 s. En OLED muestra si sys-dock está instalado.
- **Mako**: escalado espacial cuando el juego renderiza por debajo de la salida (recorte de `nvnWindowSetCrop`), con
  LSFG apagado o encendido; también bilineal. Modos Auto, Siempre y Apagado, por separado en dock y portátil.
- **Todas las optimizaciones de renut**, cada una con su opción (ver `docs/optimizations.md`) y la comprobación A/B
  byte a byte de renut (`renut_lsfg_check`) desde el overlay.
- **Perfiles por juego** en `SaltySD/plugins/lsfg-switch/profiles/<TID>/profile.ini`; el overlay los guarda.

## Instalación

Necesitas Atmosphère, Ultrahand (o Tesla) y una copia propia de Lossless Scaling.

1. Compila el paquete (ver «Compilar») y copia el contenido de `build/switch-release/sd-package/` en la raíz de la
   microSD:
   - `SaltySD/plugins/lsfg-switch.elf`: el plugin. Se carga en todos los juegos y no hace nada hasta que lo activas.
   - `SaltySD/plugins/lsfg-switch/profiles/`: perfiles.
   - `switch/.overlays/lsfg switch.ovl`: el overlay. Sustituye a `FPSLocker.ovl` (quítalo para no tener dos).
   - `switch/lsfg-switch/prepare.nro`: prepara la caché de shaders.
   - Con `-DLSFG_BUILD_SALTYNX=ON`, también `atmosphere/` y `SaltySD/` de SaltyNX sin el tope de refresco en dock.
     Sin él, usa tu SaltyNX actual (2.1.5 o posterior); los 120 Hz en dock dependerán entonces de lo que deje.
2. Copia **tu** `Lossless.dll` a `/switch/lsfg-switch/Lossless.dll`. Este proyecto no la incluye ni la incluirá.
3. Abre `prepare.nro` desde el menú de homebrew. Escribe la caché en `/switch/lsfg-switch/cache/`. También se usa
   la caché compartida de renut en `sdmc:/config/lsfg/Cache/Deko3D/` si ya la tienes.
4. Abre un juego, abre el overlay y entra en **lsfg switch**: activa la generación, elige el modo y pulsa
   **Save profile**.
5. Si el estado dice «too few window textures», el juego usa solo dos texturas de ventana (Paper Mario): guarda el
   perfil con la generación activada y **reinicia el juego**. El plugin le da a la ventana texturas propias al
   arrancar (`[presentation] window_textures`, de 3 a 5; `auto` por defecto).

Para 120 Hz en dock con una OLED hace falta [sys-dock](https://github.com/masagrator/sys-dock).

## Compatibilidad

Ningún juego está probado todavía. Los perfiles incluidos vienen de lsfg-nx.

| Juego | Title ID | Texturas de ventana | Estado |
|---|---|---|---|
| Paper Mario: La Puerta Milenaria | `0100ECD018EBE000` | 2 (necesita reiniciar con el perfil activado) | sin probar |
| Xenoblade Chronicles 2 | `0100E95004038000` | desconocido | sin probar |
| Cualquier otro juego NVN | — | — | el plugin se carga; sin probar |
| Juegos Vulkan | — | — | no soportado (solo NVN) |

Si lo pruebas, anota en el perfil el build id, el número de texturas y el resultado.

## Compilar

Requiere devkitPro (devkitA64, libnx, deko3d; devkitARM solo para SaltyNX), CMake ≥ 3.22 y Ninja.

```sh
cmake --preset switch-release            # añade -DLSFG_BUILD_SALTYNX=ON para SaltyNX sin el bloqueo
cmake --build --preset switch-release
cmake --build --preset switch-release --target sd-package
```

Tests de PC: `cmake --preset host-debug && cmake --build build/host-debug && ctest --test-dir build/host-debug`.
La ruta del proyecto puede tener espacios, salvo para SaltyNX, que se compila en una copia aparte.

## Qué está verificado

- **En PC**: compilación sin warnings; 11 tests (ondas: 84 → 41 barreras en x2, 141 → 41 en x3, 198 → 41 en x4 con
  el mismo resultado que el orden del grafo; política de modos, Auto y refresco; perfiles; Mako aritmético; caché).
- **Sin verificar en consola**: todo lo que toca la GPU o el sistema (el puente NVN ↔ deko3d, la ventana virtual,
  el hilo de presentación, el ritmo con NX-FPS, el cambio de refresco, Mako en GPU, la comprobación A/B, los
  tiempos de `docs/perf.md` y la detección de sys-dock). Varios valores de enumeraciones de NVN están deducidos y
  pueden estar mal.

## Créditos y licencia

GPL-3.0-or-later. Detalle completo en `THIRD_PARTY_NOTICES.md`.

- **PalindromicBreadLoaf**: [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) y lsfg-deko3d, la base.
- **ChanseyIsTheBest**: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), las
  optimizaciones de LSFG y Mako.
- **NaGaa95**: Cemu-nx.
- **lemasterxar5**: el modo de baja latencia.
- **eugeniosegala**: [MAKO](https://github.com/eugeniosegala/MAKO).
- **masagrator**: [FPSLocker](https://github.com/masagrator/FPSLocker) y
  [SaltyNX](https://github.com/masagrator/SaltyNX). **masagrator ha dado permiso para usar el limitador de frames y
  el desbloqueo de 120 Hz en este proyecto.**

Lossless Scaling es de sus autores; lsfg switch no incluye `Lossless.dll` ni su caché de shaders.
