# Avisos de terceros

leaven_nx se publica bajo la **GNU General Public License v3.0 o posterior** (`LICENSE`). Incluye código, o se
compila junto a código, de los proyectos siguientes. Las versiones exactas están fijadas en
`cmake/LsfgDependencies.cmake`.

## Permiso de masagrator (FPSLocker y SaltyNX)

**masagrator, autor de FPSLocker y del fork de SaltyNX, ha dado permiso para usar en leaven_nx el limitador de
frames (NX-FPS) y el desbloqueo de 120 Hz**, según consta en las instrucciones del proyecto (`leaven_nx.md`,
apartado «Licencias»). leaven_nx ya no incluye FPSLocker: su overlay es propio y FPSLocker se instala aparte si se
quiere su limitador. Con ese permiso:

- la página «Docked refresh» del overlay (`overlay/leaven_nx/source/refresh_page.hpp`) desbloquea refrescos en dock
  con el método del asistente de overclock de FPSLocker: prueba cada refresco 10 s y vuelve al anterior si no se
  confirma; usa los comandos de refresco del servicio de SaltyNX y el mismo archivo de ajustes por pantalla
  (`SaltySD/plugins/FPSLocker/ExtDisplays/`), escritos desde cero;
- el paquete puede incluir SaltyNX (`eb78f4b`) compilado con `cmake/patches/saltynx-no-dock-lock.patch`, que deja
  los datos del EDID y del enlace como estado pero no limita con ellos;
- el plugin lee el refresco del bloque compartido de NX-FPS y escribe en él los FPS que muestra, para que FPSLocker,
  si está instalado, vea los FPS reales.

El repositorio de SaltyNX no incluye archivo de licencia; su uso aquí se basa en ese permiso. Si eres masagrator y algo de esto no coincide con lo que permitiste, abre una incidencia y se retira.

## Créditos

| Proyecto | Autor | Licencia | Qué se usa |
|---|---|---|---|
| [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) (`766a9a5`) | PalindromicBreadLoaf | GPL-3.0 | La base del proyecto: plugin de SaltyNX, hooks de NVN, sesión nvdrv prestada, backend de deko3d, extracción y traducción de los shaders de Lossless Scaling, app prepare, perfiles, protocolo. |
| lsfg-deko3d (dentro de lsfg-nx y de renut) | PalindromicBreadLoaf | GPL-3.0 | El grafo y el ejecutor de LSFG sobre deko3d. |
| [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (`4618885d`) | ChanseyIsTheBest | GPL-3.0 | Las optimizaciones de LSFG (ondas, blit 2D, dibujo en historial, alturas, ritmo, caché compartida, comprobación A/B) y el Mako rápido y FP16. Ver `docs/optimizations.md`. |
| `lsfg_dxbc.cpp` de renut_nx_ultimate_base (`d3cc119d`), antes de nfsmw-nx, spacemarine-nx, evil_within-nx y dmc_devil-nx | StevensND y los colaboradores de nfsmw-nx, Bánh Mì | GPL-3.0-or-later | El conversor de los shaders DXBC de una `Lossless.dll` 3.3 o posterior (`common/dxbc`). |
| Cemu-nx | NaGaa95 | GPL | Trabajo de origen del que parte el port de renut. |
| blacklight_reswitch | lemasterxar5 | GPL | El modo de baja latencia (el limitador retiene los reales a la base). |
| [MAKO](https://github.com/eugeniosegala/MAKO) | eugeniosegala | GPL-3.0-or-later | El escalador espacial (`shaders/mako/`). |
| [FidelityFX Super Resolution 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR) (`ffx_fsr1.h`) | Advanced Micro Devices | MIT (aviso abajo) | EASU y RCAS, portados a una sola pasada (`shaders/fsr/fsr1.comp` y `shaders/fsr/fsr1_at.glsl`). |
| [SMAA](https://github.com/iryoku/smaa) (`SMAA.hlsl`, `AreaTex.h`) | Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez | MIT (aviso abajo) | SMAA 1x, reescrito en tres pasadas de cómputo (`shaders/aa/`), y parte de su tabla de áreas (`runtime/plugin/source/framegen/smaa_area.hpp`). |
| `fxaa.hlsli` de renut_nx_ultimate_base | ChanseyIsTheBest | GPL-3.0 | La fórmula de FXAA de `shaders/aa/fxaa.comp`. |
| [FPSLocker](https://github.com/masagrator/FPSLocker) | masagrator | GPL-2.0, con permiso | El método del desbloqueo de refresco en dock (ya no se incluye su código). |
| [SaltyNX](https://github.com/masagrator/SaltyNX) (`eb78f4b`) | masagrator (fork de SaltySD, shinyquagsire23) | sin archivo de licencia, con permiso | El cargador de plugins y NX-FPS. |
| [libultrahand](https://github.com/ppkantorski/libultrahand) (`v2.7.2`), con libtesla | ppkantorski; WerWolv | GPL-2.0 | La interfaz del overlay. |
| [deko3d](https://github.com/devkitPro/deko3d) (`v0.5.0`) | fincs | Zlib | API de GPU, con el parche de lsfg-nx para nvmap prestado. |
| [uam](https://github.com/PalindromicBreadLoaf/uam) | fincs (y Mesa) | Zlib / MIT | Compilador de shaders a DKSH, con el parche 19 (FP16) de renut. |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | Khronos Group | Apache-2.0 | Traducción de los shaders de Lossless Scaling. |
| libnx, devkitA64 | switchbrew, devkitPro | ISC / varios | Toolchain y librería del sistema. |

## AMD FidelityFX Super Resolution 1.0 (MIT)

El plugin incluye compilados `shaders/fsr/fsr1.comp` y `shaders/fsr/fsr1_at.glsl`, que llevan código de `ffx_fsr1.h`:

> Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
> documentation files(the "Software"), to deal in the Software without restriction, including without limitation the
> rights to use, copy, modify, merge, publish, distribute, sublicense, and / or sell copies of the Software, and to
> permit persons to whom the Software is furnished to do so, subject to the following conditions :
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
> Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
> WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
> COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
> OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## SMAA (MIT)

El plugin y la app incluyen compilados `shaders/aa/smaa_edges.comp`, `shaders/aa/smaa.comp` y `shaders/aa/late.comp`, escritos a partir
de `SMAA.hlsl`, y la tabla de `smaa_area.hpp`, sacada de `AreaTex.h`:

> Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)\
> Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)\
> Copyright (C) 2013 Belen Masia (bmasia@unizar.es)\
> Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)\
> Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> this software and associated documentation files (the "Software"), to deal in
> the Software without restriction, including without limitation the rights to
> use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
> of the Software, and to permit persons to whom the Software is furnished to
> do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in
> all copies or substantial portions of the Software. As clarification, there
> is no requirement that the copyright notice and permission be included in
> binary distributions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## stb (dominio público)

`third_party/stb` contiene `stb_truetype.h` 1.28 y `stb_image.h` 2.34, de Sean Barrett y colaboradores
(https://github.com/nothings/stb), sin cambios. La app los usa para las letras, los iconos de los juegos y el paquete de las
actualizaciones. Se distribuyen a elección como dominio público (unlicense.org) o MIT; los textos completos están al final de
cada archivo.

## QR Code generator library (MIT)

`third_party/qrcodegen` contiene `qrcodegen.hpp` y `qrcodegen.cpp` 1.8.0, de Project Nayuki
(https://www.nayuki.io/page/qr-code-generator-library), sin cambios. La app los usa para el código de «Share your settings»:

> Copyright (c) Project Nayuki. (MIT License)
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
> files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
> modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
> Software is furnished to do so, subject to the following conditions:
>
> - The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
>   Software.
> - The Software is provided "as is", without warranty of any kind, express or implied, including but not limited to the
>   warranties of merchantability, fitness for a particular purpose and noninfringement. In no event shall the authors or
>   copyright holders be liable for any claim, damages or other liability, whether in an action of contract, tort or
>   otherwise, arising from, out of or in connection with the Software or the use or other dealings in the Software.

## Lossless Scaling

leaven_nx **no incluye** `Lossless.dll` ni ningún shader derivado de él, ni en el repositorio ni en los paquetes.
Lossless Scaling es software de pago de sus autores. Cada usuario copia su propia `Lossless.dll` a la microSD y la
app `prepare.nro` genera la caché en su consola.
