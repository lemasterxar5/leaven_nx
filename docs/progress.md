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

## Camino de present (fases 1-3 en consola)
- [~] Puente NVN ↔ deko3d (`framegen/nvn_bridge.cpp`): la ventana del juego es comprimible y sin acceso de CPU, así
      que el NVN del juego copia a imágenes lineales propias que deko3d mapea. Valores de NVN deducidos.
- [~] Hilo de presentación propio (`framegen/presenter.cpp`): `planned`, `active`, `drain`, `submit_frame`,
      `before_draw`; intervalo 1 y drain en reconstrucción del swapchain, HOME, dock y cambio de modo.
- [~] N generados para x3/x4 sobre la cadena con ondas (41 barreras).
- [~] Ventana virtual (`framegen/virtual_window.cpp`) para juegos con menos texturas de las necesarias (Paper Mario
      tiene 2): texturas propias al crear la ventana si el perfil activa la generación.
- [~] Caché de shaders leída por el servicio de ficheros de SaltyNX (`sd_card.cpp`), buscando la caché de la app
      prepare por red y flow.
- [~] Comprobación A/B byte a byte (`renut_lsfg_check`) con periodo desde el overlay.
- [ ] Volcado de tiempos por pasada (`renut_lsfg_profile_passes`): solo se publican cadena y Mako.
- [ ] FSR1: cae a bilineal.
- [ ] Juegos Vulkan.

## Fase 4: FPSLocker
- [~] Limitador: el plugin escribe FPS objetivo y Display Sync en el bloque de NX-FPS (offsets empaquetados,
      comprobados contra SaltyNX 1.9.0 y eb78f4b) y pone el refresco con los comandos 10/11 de SaltyNX.
- [x] Overlay `lsfg switch.ovl` = FPSLocker 3.5.1 parcheado + páginas de lsfg switch; compila (1,4 MB).
- [x] Parche sin bloqueo de 120 Hz en el overlay y en SaltyNX; SaltyNX parcheado compila (`LSFG_BUILD_SALTYNX`).
- [~] Detección de sys-dock en OLED.

## Fase 5: Mako
- [x] Shaders `mako_fast`, `mako_fp16` (uam con H2OP) y bilineal; test aritmético en PC.
- [~] Integración: crop de `nvnWindowSetCrop`, con LSFG apagado y encendido.

## Fase 6: overlay, perfiles, README
- [x] Perfiles ampliados ([lsfg], [upscale], `window_textures`), guardado que conserva [title]/[builds]/[presentation]
      (tests en PC).
- [x] README en español, THIRD_PARTY_NOTICES.md, docs/perf.md (método; sin cifras medidas).
- [x] Paquete SD (`sd-package`) sin Lossless.dll ni caché.
- [ ] Nada publicado: sin remoto, sin push, sin release (a petición del usuario).

## Pendiente que requiere consola
Todo lo marcado [~], las cifras de `docs/perf.md`, los criterios de 60/90/120 Hz con el frameskip tester, HOME /
suspensión / cierre sin cuelgues, y decidir qué microoptimizaciones 643-648 quedan activadas.

## Pruebas en consola (Batman Arkham City, 01003F00163CE000)
- [x] Hooks NVN instalados (nninitStartup, slots lazy resueltos), ventana 1920x1080 y presentaciones vistas.
- [x] Worker en hilo del SDK, memoria del plugin en pool propio, mutex de libnx sobre address arbiter.
- [x] Sin reintentos de build fallidos (no hay tirones mientras no se genera).
- [x] Caché de shaders: el juego agota las sesiones del proceso (0x10801); la caché se lee a memoria en el main
      del plugin (SaltySDCore_ReserveMemory, 4 MiB, 208 archivos).
- [x] Frames en el hilo de presentación del juego (la ventana NVN no admite dos hilos); 3 texturas bastan
      (generado en la textura del juego, real en la siguiente).
- [x] Imágenes compartidas en el formato de la ventana (154); real copiado desde la captura NVN; generado
      dibujado con shader (las copias 2D de deko3d a imágenes pitch-linear no se veían).
- [x] Status Monitor: 60 fps (30 reales + 30 generados), generación ~6.3 ms a 1280x720.
- [~] Generados al derecho (shader de presentación invertido en Y): corregido, sin probar.
- [ ] Mako: provoca el fallo de imagen; aparcado, no descartado.

- 2026-12-20 (Batman, portátil): la interpolación mide bien (generado a 5,7 / 6,1 de los reales, 10,3 entre reales); el parpadeo y las caídas vienen de que el juego no aguanta 30 reales (27,4) con la GPU al 88 % a 384 MHz más 6,3 ms de LSFG a 720 líneas. Presentar desde un hilo propio (como renut) rompe el acquire del juego (crash NvRmSyncWait), revertido. La generación ya no bloquea el hilo del juego (se presenta en su siguiente acquire) y el generador en portátil pasa a 540 líneas por defecto. Pendiente de probar en consola.
- 2026-12-20: revertido el generador a 540 en portátil (la calidad vuelve a 720; el usuario lo pidió). Causa encontrada de que la ventana se quedara en 3 texturas: virtual_window solo admitía 2 texturas del juego y Batman tiene 3, así que la extensión se rechazaba siempre (diag 5). Ahora admite 3 (ventana con 4). Con 3 texturas y dos presentaciones por frame real, el juego espera en su acquire y no tiene margen: nueva medida "game acquire wait max" en el dump.
- 2026-12-20: con la ventana a 4 texturas el juego sube a 29,3 reales (60 presentados) y espera <1 ms en su acquire; los vídeos tienen muchos menos frames repetidos. Quedan bajones: el dump cuenta ahora los frames reales de más de 40 ms y en cuántos el plugin retuvo el hilo del juego más de 8 ms (espera de GPU de la generación, tiempo del plugin por frame). La captura de la Switch es a 30 fps y no muestra el parpadeo de 60 Hz.
- 2026-12-20: causa de los bajones medida: los 55 frames reales de más de 40 ms tuvieron al plugin reteniendo el hilo del juego más de 8 ms (máximo 28,5 ms), y la espera de GPU de la generación solo llegaba a 5,2 ms: el resto era la espera en CPU (nvnSyncWait) a que la pantalla liberase la textura del frame real. Ahora esa espera la hace la cola de NVN (nvnQueueWaitSync) y el hilo del juego sigue. Pendiente de probar.
- 2026-12-20: (1) la copia de captura ya no se espera en CPU: captura → generación → presentaciones avanzan desde las llamadas NVN del juego sin bloquearlo (los 54 frames de >40 ms tenían esa espera). (2) Fallo de calidad encontrado en el vídeo (HUD duplicado, personajes fantasma, banda oscura en el borde derecho): con draw_into_history LSFG usaba como historial las capturas de 1920x1080 con el juego en la esquina de 1280x720 y negro alrededor. Ahora draw_into_history solo se usa si la captura mide lo mismo que el recorte; si no, el frame se dibuja en la entrada del generador a su tamaño, como renut.
- 2026-12-20: el usuario ve una franja vertical de colores en el tercio derecho, pero no aparece en ninguna captura ni vídeo descargado (revisado por columnas en todos): con la Switch grabando a 30 fps de 60, los vídeos nuevos cogieron solo frames reales. Añadido "Show generated frames only" en el overlay (DebugView::generated_only, el hueco del real muestra el generado) y en el dump la diferencia generado/real por tercios.
- 2026-12-20: crash (NvRmSyncWait en el acquire del juego) al activar Emergency bypass: presentar el frame anterior después del acquire siguiente del juego rompe el orden de la ventana. before_draw vuelve a terminar el frame pendiente antes del acquire; la captura sigue sin esperarse en la presentación y avanza desde submit/flush.
- 2026-12-20: bajones restantes: los 52 frames de >40 ms seguían con el plugin reteniendo el hilo del juego hasta 28 ms en su acquire (esperando la GPU del frame anterior para presentarlo antes). Ahora, con ventana virtual y frames activos, la ventana real es solo del plugin: el acquire del juego devuelve su siguiente textura virtual al instante (su sync se señala en su cola) y el plugin adquiere y presenta las texturas reales por su cuenta, en orden. También corregido el respaldo que presentaba el índice virtual del juego directamente en la ventana.
- 2026-12-20: 120 Hz en la pantalla de la consola al conectar al dock: el limitador escribía el bloqueo de FPS de portátil y de dock a la vez, pedía el refresco nada más detectar el dock (la salida aún era la pantalla de la consola) y al soltar restauraba el refresco guardado del otro modo. Ahora: solo el bloqueo del modo actual, nunca más de 60 Hz en portátil, la generación espera 3 s tras conectar al dock antes de pedir refresco, y al volver a portátil la pantalla vuelve a 60.
- 2026-12-20: el 120 Hz al conectar al dock venía de docked_refresh_hz = 120 por defecto: en dock Auto elegía x4 @30 y escribía 120 en el bloqueo de FPSLocker (Display Sync lo aplica). Por defecto ahora 60; 90/100/120 solo si se elige en «Docked refresh».
- 2026-12-20: a petición del usuario (la pantalla seguía yendo a 120 Hz al conectar): eliminado todo control de refresco propio. El plugin nunca pide refresco (ni guarda/restaura), el overlay ya no tiene «Docked refresh», Auto se queda en 60 Hz y los modos de más de 60 solo se usan si se eligen a mano en dock. Por encima de 60 Hz solo con el asistente de overclock de FPSLocker (cuenta atrás de 10 s); el ajuste manual y el cambio de refresco de FPSLocker vuelven a sus límites originales (EDID).
- 2026-12-20: Pokémon Legends Arceus (01001F5010DFA000): ventana de 2 texturas (RGBA8), «too few window textures»: la extensión de la ventana solo se hacía si el juego ya estaba activado al arrancar (diag 2). Ahora se extiende en todos los juegos (salvo window_textures off en el perfil), para que activar desde el overlay funcione en cualquier juego.
- 2026-12-20: bajones restantes (plugin hasta 62 ms en la presentación): con 4 texturas, si los dos presents de un frame y los del siguiente coinciden en la cola no queda ninguna libre y el acquire del plugin espera 1-2 refrescos. Ventana con una textura de margen (5 en x2); el dump mide ahora el acquire del plugin («real acquire wait max»).
- 2026-12-20: los 120 Hz al conectar al dock venían del cable del usuario (Horizon OC tiene docked_display=120 a propósito); su configuración no se toca. El control de refresco propio se quedó quitado como pidió el usuario.
- 2026-12-20: Arceus genera (28,9 reales, 58 mostrados, dock 1920x1080) pero con 16 reconstrucciones del generador: su resolución dinámica cambia el recorte y cada cambio reconstruía puente y generador (frames sin generar = tirones). Ahora las copias del puente toman la textura entera, el recorte se aplica al dibujar, el tamaño del generador sale de la ventana y un recorte nuevo no reconstruye nada. draw_into_history queda desactivado (sus historiales son las capturas enteras).
- 2026-12-20: LSFG no se veía en dock (Batman, pantalla a 120 Hz, x2@60): intervalo de presentación forzado a 1, así que el generado duraba 8 ms y el real 25 ms. Ahora el refresco se lee de NX-FPS (currentRefreshRate), el intervalo es refresco / (fps reales × multiplicador) (2 en x2 con 30 reales a 120 Hz), un modo base 60 que el juego no sostiene se pacea como 30 (histéresis 42/52) y el bloqueo de NX-FPS sigue a lo mostrado.
- 2026-12-20: presentar a través de NX-FPS crasheaba (Data Abort en saltynx_core dentro de su present, al cambiar frecuencias) → revertido. Como NX-FPS no ve las presentaciones del runtime, ya no se escribe su bloqueo de FPS mientras se genera (solo daba valores raros en FPSLocker; el intervalo de presentación pacea) y el runtime escribe FPS, FPSavg y pluginActive en su bloque para que FPSLocker muestre lo presentado y deje de decir «waiting for frame».
- 2026-12-20: pantalla negra con sonido, aleatoria al entrar (sin dump ni crash; el log de SaltyNX solo cubre la carga). Dos cambios: el índice de la textura del juego en el puente sale de la misma lista con la que se creó el puente (g_map.texture_count, no el recuento de la ventana virtual), y un vigilante: si el runtime tiene la ventana y pasan 20 frames del juego sin que nada llegue a pantalla, devuelve la ventana al juego y apaga la generación hasta reiniciar, con mensaje en el overlay.
- 2026-12-20: a petición del usuario, FPSLocker se sincroniza con los frames reales: el bloqueo es la base del modo (x2@60 → 60, x4@30 → 30) y el FPS que se escribe en el bloque de NX-FPS es el real, no el total mostrado.
- 2026-12-20: «15 x2»: NX-FPS cambia el intervalo de la ventana según su bloqueo (30 a 60 Hz → 2) por detrás del hook, y con dos presents por frame real el juego bajaba a 15. El runtime reaplica su intervalo en cada frame. Pantalla negra y luego blanca parpadeante: las copias del puente no tienen comandos para un índice fuera de su lista (puente hecho antes de que la ventana fuera virtual) y no copiaban nada; ahora ese frame se muestra tal cual y el puente se rehace con todas las texturas.
- 2026-12-20: «15 x2» seguía (dump: 15 reales, acquire del runtime 33 ms = intervalo 2): con su bloqueo activo, el hook de NX-FPS ignora los intervalos positivos y solo acepta negativos (los suyos). El runtime lee el intervalo tras ponerlo y, si no tomó, lo manda en negativo.
- 2026-12-20: a petición del usuario: un solo modo, «x2» (internamente x2 base 60 ajustado al refresco; un juego por debajo de 60 se pacea como 30); Auto, x3, x4 y x2@30 fuera del overlay. El plugin ya no escribe el bloqueo de FPSLocker: es el del usuario. Vídeo más reciente de la consola copiado a Descargas.
- 2026-12-20: x2 dobla los fps reales sean los que sean (50 reales → 100): sin redondeo a 30. Cada present dura los refrescos que caben en la mitad del tiempo de trabajo del juego (medido sin las esperas a la pantalla, para no tomar un juego paceado por lento), con 3 % de margen y 30 frames de espera para cambiar.
- 2026-12-20: paquete para uso personal en `Descargas/lsfg-switch.zip` (sd-package regenerado con los binarios de f52e4a6 y un README en español con los pasos). Lleva la Lossless.dll del usuario a petición suya; está fuera del repositorio y no es una release.
- 2026-12-20: prepare.nro salía como «lsfg-nx» en el menú de homebrew; ahora se llama «Preparar shaders LSFG». Zip personal rehecho sin test-pattern.nro y con el paso de los shaders detallado.
- 2026-12-20: código fuente completo en `Descargas/lsfg-switch-codigo-fuente.zip`. Ojo: `third_party/uam-bridge` hace falta para compilar, pero `.gitignore` lo excluye y no está en git; en el zip sí va. Comprobado compilando una copia extraída (plugin, prepare y overlay; 11/11 tests de PC).
- 2026-12-20: `third_party/uam-bridge` añadido a git (un clon nuevo ya compila) y README al día: solo x2, estado real en consola, preparación de shaders y requisitos de compilación.
- 2026-12-21: a petición del usuario, lsfg switch queda en LSFG, Mako y el desbloqueo de 120 Hz, sin FPSLocker. Overlay propio sobre libultrahand (`overlay/lsfg-switch/source/main.cpp`), con cliente propio del servicio de SaltyNX (comandos 0, 7, 10, 11, 13, 16, contrastados con `saltysd_proc/source/service.c`) y página «Docked refresh»: prueba de 10 s con ZL + ZR, refrescos confirmados guardados en el `ExtDisplays/<crc>.ini` que lee SaltyNX (el mismo de FPSLocker, que puede instalarse aparte). El plugin ya no tiene limitador (`fps_target` se lee de perfiles viejos pero no se escribe). Sin probar en consola.
- 2026-12-21: Dragon Ball Sparking! Zero (010035F022078000, ventana de 2 texturas RGBA8 1280x720): «too few window textures», la ventana virtual falló (diag 5) sin decir en qué paso. Ahora el volcado da el motivo (memoria, pool, textura, comandos…) y, si no caben 5 texturas, se prueba con 4, el mínimo de x2. Pendiente de probar.
- 2026-12-21: Sparking Zero seguía sin texturas: motivo «memoria» (el asignador del juego no da ni 4 texturas). Nueva clave de perfil `[presentation] reserve_mb` (0-64): el plugin la aparta con SaltySDCore_ReserveMemory junto a la caché (una sola reserva; si se rechaza, solo la caché) y la ventana virtual la usa cuando el juego no tiene memoria. Perfil de Sparking Zero con 36 MB. Pendiente de probar.
- 2026-12-21: Con texturas, Sparking Zero se cerraba: crash en el hilo «lsfg switch», dkQueueCreate → operator new sin memoria → RaiseError (noreturn, aborta). La reserva de `reserve_mb` (ahora 0-128) entra entera en el pool del plugin (game_heap::donate) y sirve texturas, deko3d e imágenes; sin la memoria que pide la construcción no se construye nada (mensaje «not enough memory for generation») en vez de abortar. Perfil de Sparking Zero: 84 MB. Pendiente de probar.
- 2026-12-21: Con 84 MB la construcción ya funcionaba, pero el primer frame abortaba en RHIThread (dkCmdBufBindImages → appendCtrlCmd → sin memoria). Tras construir se exige un margen de 4 MiB libres en el pool (si no, se suelta el generador y se avisa) y el volcado muestra «free after build». Perfil de Sparking Zero: 112 MB. Pendiente de probar.
- 2026-12-21: Con 112 MB cayó el decodificador de vídeo del juego (NvMMNvxRunWorkerThread, puntero nulo): al juego le faltaba memoria. Perfil de Sparking Zero: vuelta a 84 MB y generador a 540p (height_docked/handheld) para necesitar ~20 MB menos. Pendiente de probar.
- 2026-12-21: Con 84 MB y el generador a 540p la generación funcionó (14,6 MB libres), pero el vídeo del juego se quedó sin memoria. 60 optimizaciones de memoria idénticas píxel a píxel estudiadas, 20 aplicadas (docs/optimizaciones-memoria.md): scratch de la cola 64→4 KiB/warp, salidas del puente 4→2, imagen de Mako solo con Mako, cola de la caché al pool, copias de shaders liberadas, margen 1 MiB, estimación realista, trozos de 2 MiB. Perfil: generador a 720p otra vez, reserva 62 MB. Pendiente de probar.
- 2026-12-21: Separadas optimizaciones de protecciones. 20 optimizaciones reales idénticas píxel a píxel (docs/optimizaciones-memoria.md): además de las de memoria, precarga sin duplicados (−1,4 MB), Mako directo a la entrada del generador (−4,2 MB, −1 pase y −1 barrera por frame), salida real solo con Mako (−3,7 MB), 2 trozos de comandos, copias del puente al recorte, binds repetidos fuera, caché elegido por cabecera, muestreo de diagnóstico cada 30 frames. Perfil de Sparking Zero: 54 MB. Pendiente de probar.
- 2026-12-21: Con 58 MB reservados la generación iba (11,8 MB libres en el pool) y el vídeo del juego volvió a caer en NvMMLiteOpenBlock: no es el heap. Hipótesis: el canal de GPU y el espacio de direcciones de deko3d viven en la sesión nvdrv del juego, cuya memoria (nv::InitializeGraphics) el juego dimensiona para sí. Nueva clave `nv_memory_mb`: se aparta con la reserva y se da a nv::InitializeGraphics en lugar de la del juego. El volcado muestra la del juego y la dada. Perfil: reserve_mb 50, nv_memory_mb 24; estimación ajustada al relleno real de 128 filas. Diagnósticos empaquetados en 64 KiB (bloque lleno). Pendiente de probar.
- 2026-12-21: El gancho de nv::InitializeGraphics puesto en main hizo abortar a rtld (User Break en nnrtld, antes de entrar al juego): en main el juego aún no está reubicado. Ahora main solo aparta la región y el gancho se pone en la instalación diferida (nninitStartup como muy tarde), como el de nvnBootstrapLoader.
- 2026-12-21: Con 24 MB dados a nv::InitializeGraphics (el juego da 12) volvió a caer el vídeo: no es memoria del driver. Causa encontrada desensamblando libnx: nvFenceWait toma eventos de nvhost-ctrl desde el 0, los registra en la sesión nvdrv (la del juego, prestada) y no los suelta hasta nvFenceExit; la biblioteca nv del juego también elige desde el 0, así que el decodificador de vídeo no puede registrar el suyo y NvMMLiteOpenBlock lee un puntero nulo. nv_fence.cpp envuelve nvFenceWait/nvMultiFenceWait (--wrap): eventos 63..48, registrados solo durante la espera y liberados al terminar. Perfil sin nv_memory_mb. Pendiente de probar.
- 2026-12-21: El cambio de eventos no lo arregló (mismo crash, mismos registros; X12/X13 contienen "el handl", texto de un mensaje de NvMM sobre un handle de canal: NvRmChannelOpen falla). Nueva causa: nv_session prestaba la PRIMERA sesión nvdrv del proceso, y un juego tiene varias (la de gráficos y la del módulo multimedia). Ahora el gancho de nv::InitializeGraphics (siempre armado) marca su hilo y la sesión que ese hilo conecta es la que se presta; si no se identifica, la primera como antes. El volcado muestra sesiones conectadas, cuál es la de gráficos y en cuál está el runtime. Pendiente de probar.
- 2026-12-21: Volcado el módulo multimedia del juego desde el plugin y desensamblado: NvMMLiteOpenBlock (libnvmmlite_video) → NvMMDecTVMRCreateParser llama a NvRmChannelOpen (importado, módulo NVDEC 0x75/0x76), falla, registra "Could not get NVDEC Channel handle" (línea 7137 = X5 de los informes) y su limpieza lee un puntero nulo. Solo hay una sesión nvdrv (gráficos), en la que ya estaba el runtime. Ahora se vigila NvRmChannelOpen del juego: reintento 100 ms; si sigue fallando se para con x0=LSFGNVDC, x1=NvError, x2=módulo, x3=intentos para el informe; y se vuelca nnSdk (lsfg-nvrm.bin) para leer NvRmChannelOpen por dentro.
- 2026-12-21: Resultado de la vigilancia: NvRmChannelOpen del juego devuelve 0x30012 para NVDEC (módulo 0x75) en los 50 intentos. En nnSdk, 0x30012 sale si falla abrir el dispositivo o pasarle el fd de nvmap (ioctl 0x40044801). Ahora, al fallar, el runtime devuelve su canal de GPU (Gpu::release_queue: dispositivo y bloques se quedan), muestra los fotogramas del juego tal cual, reintenta, y retoma el canal cuando el juego cierra el suyo (NvRmChannelClose). Si aun así falla, se para con x4 = canal devuelto. Pendiente de probar.
- 2026-12-21: Con el canal de GPU devuelto (x4=1) NvRmChannelOpen siguió fallando: no es el canal. NvOsDrvOpen se queda el error del servicio. Ahora, al fallar, el runtime repite en la misma sesión cada paso con errores crudos de nvdrv: abrir /dev/nvhost-nvdec (x5), SET_NVMAP_FD con el fd de nvmap del juego (x6) y con el de deko3d (x7), abrir /dev/nvhost-ctrl (x8, límite de ficheros), fds de nvmap juego<<32|deko3d (x9), fd obtenido (x10).
- 2026-12-21: CAUSA ENCONTRADA. La sonda dio: abrir /dev/nvhost-nvdec = 0 (bien), SET_NVMAP_FD con el fd de nvmap del juego (0x01720001) = 0x3000f (falla), con el de deko3d (0x01720007) = 0 (bien), abrir /dev/nvhost-ctrl = 0 (sin límite de ficheros). Con dos /dev/nvmap en la sesión, el servicio solo acepta el último abierto para canales nuevos: el /dev/nvmap propio de deko3d dejaba inválido el del juego para NvRmChannelOpen (NVDEC). Arreglo: nv_service.c hace que nvOpen("/dev/nvmap") devuelva el fd del juego (NvRm_MemmgrGetIoctlFile) y que nvClose no lo cierre. Las teorías anteriores (heap, memoria de nvdrv, eventos, sesión, canal de GPU) quedan descartadas. Pendiente de probar.
- 2026-12-21: Con el fd de nvmap del juego el juego no llegó a abrirse: el worker se quedó en la etapa 1 (build, al crear deko3d). El único cambio nuevo era un static local con guardia en lsfg_plugin_game_nvmap_fd, la única guardia C++ del plugin (__cxa_guard_acquire en un hilo del juego). Ahora el puntero a NvRm_MemmgrGetIoctlFile se resuelve en main y no queda ninguna guardia en el binario; marcas de etapa dentro de Gpu::create (30-33) y del nvmap (40-42) para ver dónde para si vuelve a colgarse. Quitados los volcados de módulos del arranque y borrados de la SD (18 MB).
- 2026-12-21: Con el nvmap del juego el juego pasó del botón; luego se congeló y cayó en RHIThread: deko3d sin memoria al pedir un trozo de control (appendCtrlCmd → ObjBase new → abort). Causa: fallo de deko3d en CmdBuf::clear, que solo devuelve a la lista libre el trozo de control más nuevo y pierde los demás (lista enlazada por m_next): unos 12 KiB por fotograma, lo que medían los volcados (9,5 → 7 MB en ~200 fotogramas). Parche cmake/patches/deko3d-ctrl-chunk-leak.patch y dk_cmdbuf.cpp compilado en lsfg_deko3d_interop (enlazado antes que deko3d; verificado el clear() con el bucle en el ELF). Además, con menos de 512 KiB libres el fotograma se muestra sin generar en vez de abortar.
- 2026-12-21: Sparking Zero funciona con generación. 20 optimizaciones de GPU idénticas píxel a píxel (docs/optimizaciones-gpu.md), 10 de LSFG y 10 de Mako. LSFG: sin vaciados de L2 redundantes, barrera ligera antes de las presentaciones, presentaciones desde las tablas de la cadena, begin según lo que lo precede, frames no vistos solo con el prepass en sus propias olas (34 dispatches y 9 barreras de 100 y 41), copia y presentación NVN en un vaciado. Mako: tile de texels y lumas en memoria compartida, pesos por columna y fila, uniformes precalculados, prueba plana solo con umbral, parámetros subidos solo si cambian. Verificado comparando el TGSI de uam y con pruebas nuevas en mako_tests; 643/644/646/648 pasan a ser siempre. Arreglado: con Mako, las copias de presentación cortaban la imagen escalada al recorte del juego. Subido a la consola; pendiente de medir gen time (era 4866 µs).
