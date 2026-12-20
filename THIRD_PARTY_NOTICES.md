# Avisos de terceros

lsfg switch se publica bajo la **GNU General Public License v3.0 o posterior** (`LICENSE`). Incluye código, o se
compila junto a código, de los proyectos siguientes. Las versiones exactas están fijadas en
`cmake/LsfgDependencies.cmake`.

## Permiso de masagrator (FPSLocker y SaltyNX)

**masagrator, autor de FPSLocker y del fork de SaltyNX, ha dado permiso para usar en lsfg switch el limitador de
frames (NX-FPS) y el desbloqueo de 120 Hz**, según consta en las instrucciones del proyecto (`lsfg switch.md`,
apartado «Licencias»). Con ese permiso:

- el overlay `lsfg switch.ovl` es FPSLocker 3.5.1 (`adaeb40`, GPL-2.0) con las páginas de lsfg switch añadidas y el
  parche `cmake/patches/fpslocker-lsfg-switch.patch`, que quita el bloqueo de refresco en dock (la condición de
  ≥ 70 Hz de los asistentes, la lista fija de refrescos permitidos y el tope por EDID y enlace DP) y conserva la
  reversión automática a los 10 s;
- el paquete puede incluir SaltyNX (`eb78f4b`) compilado con `cmake/patches/saltynx-no-dock-lock.patch`, que deja
  los datos del EDID y del enlace como estado pero no limita con ellos;
- el plugin escribe en el bloque compartido de NX-FPS (FPS objetivo y Display Sync) y usa los comandos de refresco
  del servicio de SaltyNX.

FPSLocker se distribuye bajo GPL-2.0 y el repositorio de SaltyNX no incluye archivo de licencia; su uso aquí se basa
en ese permiso. Si eres masagrator y algo de esto no coincide con lo que permitiste, abre una incidencia y se retira.

## Créditos

| Proyecto | Autor | Licencia | Qué se usa |
|---|---|---|---|
| [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) (`766a9a5`) | PalindromicBreadLoaf | GPL-3.0 | La base del proyecto: plugin de SaltyNX, hooks de NVN, sesión nvdrv prestada, backend de deko3d, extracción y traducción de los shaders de Lossless Scaling, app prepare, perfiles, protocolo. |
| lsfg-deko3d (dentro de lsfg-nx y de renut) | PalindromicBreadLoaf | GPL-3.0 | El grafo y el ejecutor de LSFG sobre deko3d. |
| [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (`4618885d`) | ChanseyIsTheBest | GPL-3.0 | Las optimizaciones de LSFG (ondas, blit 2D, dibujo en historial, alturas, ritmo, caché compartida, comprobación A/B) y el Mako rápido y FP16. Ver `docs/optimizations.md`. |
| Cemu-nx | NaGaa95 | GPL | Trabajo de origen del que parte el port de renut. |
| blacklight_reswitch | lemasterxar5 | GPL | El modo de baja latencia (el limitador retiene los reales a la base). |
| [MAKO](https://github.com/eugeniosegala/MAKO) | eugeniosegala | GPL-3.0-or-later | El escalador espacial (`shaders/mako/`). |
| [FPSLocker](https://github.com/masagrator/FPSLocker) (`adaeb40`) | masagrator | GPL-2.0, con permiso | El overlay y el control de refresco. |
| [SaltyNX](https://github.com/masagrator/SaltyNX) (`eb78f4b`) | masagrator (fork de SaltySD, shinyquagsire23) | sin archivo de licencia, con permiso | El cargador de plugins y NX-FPS. |
| libtesla (en FPSLocker) | WerWolv, masagrator | GPL-2.0 | La interfaz del overlay. |
| rapidyaml / c4core (en FPSLocker) | Joao Paulo Magalhaes | MIT | Lectura de los parches de FPSLocker. |
| asmjit (en FPSLocker) | Petr Kobalicek | Zlib | Generación de parches de FPSLocker. |
| [deko3d](https://github.com/devkitPro/deko3d) (`v0.5.0`) | fincs | Zlib | API de GPU, con el parche de lsfg-nx para nvmap prestado. |
| [uam](https://github.com/PalindromicBreadLoaf/uam) | fincs (y Mesa) | Zlib / MIT | Compilador de shaders a DKSH, con el parche 19 (FP16) de renut. |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | Khronos Group | Apache-2.0 | Traducción de los shaders de Lossless Scaling. |
| libnx, devkitA64 | switchbrew, devkitPro | ISC / varios | Toolchain y librería del sistema. |

## Lossless Scaling

lsfg switch **no incluye** `Lossless.dll` ni ningún shader derivado de él, ni en el repositorio ni en los paquetes.
Lossless Scaling es software de pago de sus autores. Cada usuario copia su propia `Lossless.dll` a la microSD y la
app `prepare.nro` genera la caché en su consola.
