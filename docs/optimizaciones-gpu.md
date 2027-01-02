# Optimizaciones de GPU (idénticas píxel a píxel)

Segunda ronda, después de las de memoria (docs/optimizaciones-memoria.md):
10 de LSFG y 10 de Mako. Ninguna cambia un solo píxel de lo que se presenta.
Las protecciones no cuentan.

Punto de partida medido en Sparking Zero (volcado del overlay): generador
960x540, recorte 1280x720, x2 a 30 reales, Mako apagado, gen time medio
4866 µs (máximo 63680). El grafo de x2 tiene 100 dispatches en 42 olas
(41 barreras); la etapa 0 (prepass) son 34.

## Cómo se comprobó que son idénticas

- Barreras y cachés: leídas en el código de deko3d de la compilación
  (`_deps/deko3d-src`):
  - `Queue::postSubmitFlush` graba tras cada `dkQueueFlush` una barrera que
    invalida imágenes, shaders, descriptores y L2. Se ejecuta al empezar el
    envío siguiente, después de lo que el CPU escribió para él.
  - `signalFence(flush=true)` limpia la L2 (`SyncptAction` con `FlushCache`)
    antes de que el CPU vea la valla.
  - `DkBarrier_Primitives` es `WaitForIdle` del 3D, que espera también a
    los compute.
  - Cada lista termina con una barrera completa, y el presentador espera su
    valla antes de grabar la siguiente.
- Shader de Mako: el original y el nuevo se compilan con `uam -t` y se
  compara el TGSI con los temporales renumerados y los inmediatos por su
  valor.
  - Los 30 cálculos de los pesos cúbicos son los mismos, en el mismo orden y
    con las mismas constantes.
  - El resto del pixel (las 8 muestras con sus pesos, el recorte, las
    lumas, el contraste, el realce y la escritura) hace la misma secuencia de
    operaciones.
  - Solo cambia de dónde vienen los operandos: memoria compartida,
    uniformes o posiciones exactas.
  - Ningún resultado que antes era un producto con un solo uso alimenta
    ahora una suma: nouveau no fusiona en FMA nada que antes no fusionara.
- Pruebas del PC (11/11), y una nueva en `mako_tests`:
  - Las posiciones de las muestras de los bordes y los límites del clamp son
    los valores de antes bit a bit, con orígenes de 0 a 2048 y texels de -2
    a 2050.
  - El tile de cada grupo contiene los texels que pide cada pixel, para
    escalas de 1,0 a 2,0 (720→1080, 540→1080, 1366→1920…). A 2:1 se comprueba
    que entra el camino de reserva.
  - `3 * sharpness` en el CPU es el mismo producto en los 1001 pasos del
    deslizador.
- LSFG, el frame de solo prepass: `order_tests` comprueba que el prepass
  solo deja a los frames siguientes lo mismo que la cadena entera.
  - Ninguna imagen que pasa de un frame al siguiente la escribe una etapa
    posterior.
  - El prepass no lee nada que escriban las etapas posteriores.
  - Hay una prueba negativa: si se mueve un dispatch del prepass a la etapa
    1, la comprobación falla.

## LSFG: 10 optimizaciones

| # | Optimización | Ahorro |
|---|---|---|
| 1 | `begin()` de la cadena sin limpiar ni invalidar la L2 (lo hace deko3d al empezar cada envío) | 1 vaciado de L2 a memoria y 1 invalidación por frame; la cadena lee su entrada desde la L2, no desde la memoria |
| 2 | Barrera final de la lista sin L2: la valla ya limpia la L2 antes de que el CPU la vea, y NVN lee a través de la misma L2 | 1 vaciado + invalidación de L2 por frame |
| 3 | Barrera antes de las presentaciones (`end_for_present`): `Primitives` + texturas, en vez de vaciar el procesador de comandos (`Full`, con corte sin prefetch) e invalidar descriptores | 1 vaciado del procesador de comandos y 1 invalidación de descriptores por frame mostrado |
| 4 | Sin barrera de cierre si no se dibuja nada después de la cadena (calentamiento, bypass) | 1 vaciado completo en esos frames |
| 5 | Frames cuyo generado no se va a ver: solo el prepass, en sus propias olas (antes la opción 648 saltaba dispatches de las olas completas y con ellos la barrera de la ola si el saltado era el primero) | 34 dispatches y 9 barreras en vez de 100 y 41 (66 % menos), en el calentamiento tras cada reinicio y con el bypass de emergencia |
| 6 | Si la cadena es lo primero de la lista (captura directa al historial, sin Mako): sin espera, solo invalida las texturas | 1 vaciado completo por frame en ese modo |
| 7 | Tras la copia 2D de la entrada (el caso de Sparking Zero): sin invalidar descriptores; el motor 2D no usa tablas | 2 invalidaciones (TIC + TSC) por frame |
| 8 | Las presentaciones de los generados muestrean desde las tablas de la cadena: un descriptor por frame generado y un sampler idéntico al del runtime, escritos al crear el generador | 2 cambios de tabla, 1 invalidación de descriptores y 1 descriptor escrito por el CPU por frame mostrado |
| 9 | La copia NVN y la presentación en un solo vaciado de la cola de NVN (la cola respeta el orden) | 1 envío a la GPU (ioctl de kickoff) menos por presentación: 2 por frame real a x2 |
| 10 | Frame real mostrado solo (generado no listo, bypass o tarde): se presenta desde la captura (recorte y margen) y no copiando la textura entera del juego | La copia baja al recorte más 16; en Sparking Zero no cambia nada (recorte = textura) |

Las opciones 643, 644, 646 y 648 pasan a ser siempre así: sus casillas del
overlay ya no hacen nada y no salen como activas.

## Mako: 10 optimizaciones

| # | Optimización | Ahorro por pixel de salida |
|---|---|---|
| 1 | Tile de 12x12 texels por grupo en memoria compartida: los 4 `texelFetch` de cada pixel salen de ahí (si un pixel se saliera, los pide él mismo) | De 4 lecturas de textura a unas 0,6-0,8 (720→1080: un grupo de 8x8 necesita unos 7x7 texels) |
| 2 | La luma de cada texel del tile se calcula una vez al cargarlo | De 4 productos escalares (12 FMA) a unos 0,7 |
| 3 | Pesos cúbicos por columna y por fila: el grupo los calcula para sus 8 columnas y 8 filas (antes los 64 pixels hacían los dos ejes) | 26 operaciones y 2 recíprocos (MUFU) por pixel pasan a 16 por grupo; el pixel lee 2 `vec4` |
| 4 | Límites del clamp y `3 * sharpness` calculados en el CPU | Unas 5 operaciones |
| 5 | Origen y último texel del recorte como enteros en los uniformes | 4 conversiones float→int y 1 resta |
| 6 | Muestras de los bordes (-1 y +2) en una suma: `b + (origen - 0,5)` es exactamente `((b - 1) + origen) + 0,5` | Unas 8 sumas |
| 7 | Prueba de zona plana saltada con una rama uniforme cuando el umbral es 0 (por defecto): ningún pixel podía tomarla | 3 restas, 2 máximos y una comparación |
| 8 | Mako es lo primero de la lista: enlaza sus tablas sin invalidar descriptores (deko3d acaba de hacerlo) | 1 invalidación de descriptores por frame |
| 9 | Parámetros en su propia región del buffer de uniformes, subidos solo si cambian (recorte, tamaños, deslizadores) | 112 bytes de constantes y su actualización por frame, casi siempre 0 |
| 10 | Con Mako y generación, una marca de tiempo menos: la de después de Mako es el inicio de la cadena (no hay nada entre las dos) | 1 escritura de informe por frame |

Mako rápido se compila de 4352 a 5888 bytes (cargador del tile y de los
pesos).

## Arreglo aparte (no cuenta como optimización)

Con Mako, la ventana muestra la textura entera (el recorte pasa a toda la
textura), pero las copias de presentación del puente se grababan solo sobre
el recorte del juego más el margen. En un juego cuyo recorte es más pequeño
que su textura, la imagen escalada salía cortada. Ahora esas copias toman
la textura entera cuando el puente tiene la salida de Mako.

## Cambio en el volcado

«gen time» se mide solo en los frames que se dibujan (o en los que pasa la
comprobación): un frame que no se muestra ya no cierra la cadena con una
barrera, así que su marca de tiempo no esperaría a la cadena.

## Descartadas

| Idea | Por qué no |
|---|---|
| `texelFetch` en lugar de las 4 muestras filtradas en esquinas enteras | El filtro de la GPU calcula la posición con 8 bits de fracción tras `c * tex_inv`; no da exactamente el texel |
| Mako como shader de fragmento hacia la salida pitch-linear | Cambia la conversión a UNORM (ROP en vez de la del shader); sin prueba de que sea igual |
| Mako escribiendo directo en la salida del puente | Las escrituras a las salidas pitch-linear ya dieron problemas (2D); sin prueba |
| Copias escaladas de NVN | Otro filtro |
| Puente en block-linear | Las copias de NVN a la ventana cambian de camino; sin prueba |
| Renombrar imágenes para tener menos olas | 42 olas ya es el camino crítico de solo lecturas tras escrituras |
| Samplers sin filtro de mip (647) | Sin ganancia: las imágenes tienen un nivel |
| Valla sin limpiar la L2 | El CPU lee marcas de tiempo y la comprobación a través de ella |
| Quitar la invalidación de texturas tras Mako cuando lo siguiente es una copia 2D | No se puede probar que el motor 2D no lea por la caché de texturas |
| Barrera final sin invalidar texturas | NVN lee las salidas en otro canal; sin prueba |
| Barrera final sin `Full` | La valla debe ver todo el trabajo terminado |
| Saltar el realce con nitidez 0 | Exacto, pero el valor por defecto es 0,5 |
| Alfa del bilineal solo en la rama plana | Menos de 6 operaciones; no compensa la rama |
| Grupos de 16x8 en Mako | Mismos valores, pero sin medida de que sea más rápido |
| Quitar la comprobación de límites del pixel | 1280x720 y 1920x1080 son múltiplos de 8, pero otros tamaños no |
| Descriptores fijos para Mako | El ahorro es de CPU, no de GPU |
| Prepass solo en frames que la GPU acabará tarde | Se sabe después de ejecutarlos |

## Cómo medirlo

Compara con lo de antes:
- «gen time» en el volcado del overlay: el medio era 4866 µs.
- Con Mako activado, el tiempo de Mako en la línea de estado del overlay
  («Mako from 1280x720, X.XX ms»).

Lo que más debería notarse:
- En Sparking Zero sin Mako: los puntos 1, 2, 3, 7, 8 y 9 de LSFG.
- Con Mako: los puntos 1 a 3 de Mako.

# Tercera ronda: LSFG, de una partida de Sparking Zero en portátil

## Lo que dio la partida

Volcado del overlay (Dragon Ball Sparking! Zero, portátil):
- ventana y recorte 1280x720, generador 1280x720, flujo 1/4, red rápida;
- x2 a 30 reales, 857 frames generados mostrados, sin atascos de GPU;
- gen time medio 3680 µs, máximo 35912 µs;
- 86 de 862 frames reales tardaron más de 40 ms, y en 85 de ellos el
  plugin retuvo el hilo del juego más de 8 ms esperando a la GPU.

La GPU no da abasto con el juego y la cadena juntos, así que cada
microsegundo que se le quita a la cadena se nota también en esas esperas.

## Dónde se va el tiempo de la cadena

Con el grafo de esa configuración (`lsfg-inspect` y un analizador de las
olas):
- 100 dispatches en 42 olas, 5923 grupos en total.
- Solo dos pases tienen tamaño:
  - `mipmaps`, la primera ola: lee 3,6 MB.
  - `generate`, la última: 3600 grupos, lee 7,3 MB y escribe 3,6 MB.
- Las otras 40 olas mueven de 1 a 60 grupos y unos pocos KB. Se paga la
  latencia de cada ola, no el ancho de banda.

Al leer deko3d (`_deps/deko3d-src`) salieron tres costes ocultos que
alargaban esa latencia. Ninguno cambia un dato:
- **La cola tenía un solo hueco para trabajos de compute**
  (`maxConcurrentComputeJobs = 1`, desde que se creó `gpu.cpp`).
  `ComputeQueue::dispatch`, cuando el anillo da la vuelta, espera a que la
  GPU quede libre (`WaitForIdle` de compute) e invalida la caché de
  constantes. Con un hueco, pasaba antes de cada dispatch salvo el primero.
  Las olas, pensadas para que sus dispatches corran a la vez, iban de uno
  en uno: 99 esperas de más por frame.
- **La memoria de comandos propia de la cola se quedó en el mínimo**
  (64 KiB, envío a los 8 KiB). Ahí escribe deko3d el QMD y las constantes
  de cada dispatch, unos 0,9 KiB, es decir, 88 KiB por frame. Por eso
  enviaba trabajo a la GPU cada nueve dispatches más o menos: unas 11
  veces por frame, en mitad de la cadena. Tras cada envío,
  `Queue::postSubmitFlush` invalida todas las cachés y vacía e invalida la
  L2, que es compartida con el juego.
- **Cada 4 KiB de esa memoria (1/16) deko3d emite una valla interna:**
  unas 22 por frame.

## LSFG: las optimizaciones de esta ronda

| # | Optimización | Ahorro |
|---|---|---|
| 1 | Anillo de trabajos de compute de 1 a 128 huecos (el valor por defecto de deko3d, 1 KiB cada uno) | 99 esperas de GPU libre y 100 invalidaciones de la caché de constantes por frame pasan a una cada 128 dispatches. Los dispatches de cada ola vuelven a correr a la vez: 42 tramos en serie en vez de 100 |
| 2 | Memoria de comandos de la cola de 64 a 512 KiB, con el envío a los 256 KiB | Unos 11 envíos por frame dentro de la cadena pasan a ninguno en un frame normal. Cada uno costaba una llamada al kernel e invalidar todas las cachés, además de vaciar e invalidar la L2 |
| 3 | Con esa misma memoria, una valla interna cada 32 KiB en vez de cada 4 KiB | De unas 22 vallas por frame a unas 3 |
| 4 | Caché de texturas invalidada entre olas solo si una imagen se muestrea, después se escribe y luego se vuelve a muestrear. Ningún shader de la cadena lee una imagen de escritura: 0 `OpImageRead` en los 50 módulos, de las dos redes | De 41 invalidaciones por frame a 7, igual con las dos redes y con todos los modos y flujos. Lo que la cadena relee de olas anteriores (las salidas del prepass, la imagen constante de 4x4) sigue en la caché |
| 5 | Sin invalidar la caché de texturas al empezar la cadena (tras la copia 2D, Mako o el dibujo de la entrada): deko3d la invalida al empezar cada envío, y lo anterior a la cadena solo muestrea la captura, que la cadena no lee | 1 invalidación por frame |
| 6 | Sin invalidar la caché de texturas antes de dibujar el generado: nada lo muestreó desde el inicio del envío, porque la comprobación lo lee por copia y no muestreándolo | 1 invalidación por frame mostrado |
| 7 | En cada ola, primero el dispatch que cubre más píxeles (el más largo primero) | Los dispatches pequeños rellenan la cola del grande en vez de retrasar su arranque; ahora que corren a la vez, sí importa |

## Cómo se comprobó que son idénticas

- **1 a 3** solo cambian cuándo deko3d mete sus propias esperas y envíos, y
  en qué hueco de memoria va cada trabajo. El contenido de cada trabajo es
  el mismo. Las dependencias entre dispatches ya las cubren las barreras
  de las olas, comprobadas para cada fase con `order::same_result` contra
  el orden del grafo. Cada dispatch lee exactamente lo mismo que antes.
- **4 a 6**: la caché de texturas solo guarda líneas de imágenes
  muestreadas. Solo puede tener una línea vieja si la imagen se escribe
  después de haberse muestreado. Por eso:
  - `same_result` sigue ahora ese modelo;
  - una prueba nueva quita una a una las 7 invalidaciones que quedan y
    comprueba que se detecta la falta de cada una;
  - otra prueba comprueba que ningún pase muestrea un frame generado ni
    escribe en una imagen de historial (las que escribe la copia antes de
    la cadena), en todas las fases;
  - las imágenes no comparten líneas de caché ni memoria: el bloque de la
    cadena las coloca una tras otra, cada una alineada al menos a 512 bytes
    y ocupando GOBs enteros, y el historial y los generados tienen bloque
    propio;
  - los uniforms de la cadena se escriben una vez al crearla y cada
    dispatch lleva su propia copia del trabajo, así que quitar las esperas
    de 1 no deja a dos dispatches compartiendo datos que cambien. Las
    barreras de las olas son `DkBarrier_Primitives`, que según deko3d
    «completa todas las primitivas y trabajos de compute anteriores».
- **7**: dentro de una ola ningún dispatch toca una imagen en la que escriba
  otro. Una prueba comprueba, en cada fase, red, modo y flujo y a 1280x720,
  1920x1080, 960x540 y 1366x768, que el orden nuevo pasa `same_result` con
  las mismas barreras e invalidaciones. El plugin lo vuelve a comprobar al
  crear el generador y se queda con el orden anterior si no pasa.
- Pruebas del PC: 11/11.

## Estudiadas y descartadas

| Idea | Por qué no |
|---|---|
| Menos barreras entre olas | Las 41 son dependencias reales: cada ola lee o reescribe algo de la anterior. Es el camino crítico del grafo (prepass, 7 niveles de la pirámide gamma con 5 pases cada uno, `generate`) |
| Usar las capturas como historial y saltarse la copia 2D (7,4 MB por frame) | Solo sería idéntico con el recorte igual a la ventana y el generador a su tamaño. Si la resolución cambia, pasar de un camino a otro reinicia la cadena, y durante el calentamiento se ven frames reales donde ahora se ven generados. Necesita una transición que copie el historial. Además, muestrear una imagen pitch-linear podría costar en `mipmaps` y `generate` parte de lo ahorrado; sin medida |
| Escribir el generado directo en la salida del puente, sin el dibujo (7,4 MB por frame) | Solo es idéntico si el dibujo actual es una copia exacta, y eso depende de cómo redondea el muestreador la posición (8 bits de fracción). Hace falta comprobarlo en la consola comparando las dos imágenes |
| Final de la lista sin invalidar texturas | NVN lee las salidas desde otro canal; sin prueba |
| `DkBarrier_Primitives` en lugar de `Full` tras la copia 2D | `Full` espera con el `SetReference` del host; no está probado que el `WaitForIdle` del 3D espere al motor 2D |
| Volver a la prioridad media de la cola | Cambia quién usa antes la GPU, no cuánto gasta |
| Copiar solo la parte usada de cada trabajo de compute (parche de deko3d) | Las texturas y las imágenes van al final de la estructura: se copiaría casi todo igual |
| Unir los dispatches del mismo shader de una ola | Hay que cambiar el shader |
| Poner las constantes como inmediatos en los shaders | El compilador pliega operaciones entre constantes; sin prueba de que dé los mismos bits |
| Bajar los registros para tener más ocupación | Con dispatches de 1 a 60 grupos la ocupación no es lo que frena |
| Valla final sin vaciar la L2 | El CPU lee las marcas de tiempo a través de ella |

## Coste en memoria

La cola usa 575 KiB más: 448 KiB de memoria de comandos y 127 KiB de
trabajos. La estimación de la construcción pasa de 2 a 2,5 MiB para el
dispositivo y la cola. Si un juego se queda corto, «Plugin asks for» del
overlay ya lo cuenta.

## Cómo medirlo

Hay que comparar con la partida anterior, en el volcado del overlay:
- «gen time», que era de 3680 µs de media;
- «real frames over 40 ms» y «plugin held over 8 ms», que eran 86 y 85.

# Cuarta ronda: Mako, menos GPU y memoria sin cambiar un píxel

## Lo que dio el volcado (Burnout Paradise, dock, 23-12)

- El juego dibuja 1600x900 dentro de una ventana de 1920x1080: Mako en
  «Auto» se activa (recorte menor que la ventana).
- La última pasada de Mako midió 7037 µs, más que la cadena de LSFG
  (4153 µs de media), con el generador a 720 líneas.
- «FP16» está pedido en el overlay, pero esta compilación no lleva el
  shader FP16 (`LSFG_UAM_H2OP_TOOL` vacío): Mako corre en FP32, con más
  precisión.
- Con el generador más pequeño que la ventana, cada frame real hacía:
  Mako → su imagen de 1920x1080 → copia 2D de la ventana entera a la
  salida del real (8,3 MB leídos y 8,3 MB escritos por frame real).

## Las optimizaciones

| # | Optimización | Ahorro |
|---|---|---|
| 1 | Mako escribe él mismo la salida del frame real (segunda imagen del shader, `both`): la copia 2D de su imagen a esa salida después de la cadena desaparece | Por frame real a 1080p: 8,3 MB de lectura y una pasada entera del motor 2D (queda la escritura, que se solapa con la aritmética de Mako); unos 0,5 GB/s menos de memoria a 30 reales |
| 2 | Mako solo (sin generador): escribe directo en la salida y no tiene imagen propia | 8,3 MB de memoria a 1080p (3,5 MB a 720p) y la misma copia |
| 3 | Pixel cuyos cuatro texels son un solo color: guarda ese color al momento, sin muestras, sin pesos, sin realce | En zonas planas (cielo con bandas, menús, HUD, bordes de un color) un grupo de 8x4 pixels se salta todo el filtro |

## Por qué son idénticas

- 1 y 2: es la misma escritura (`imageStore`, conversión a RGBA8 del
  hardware) que antes iba a la imagen de Mako, ahora también a la salida,
  que es RGBA8 igual. La copia 2D entre dos RGBA8 del mismo tamaño es
  exacta, así que la salida tenía ya esos mismos bytes. Con ventanas
  RGBA8 (formato 37, el de Burnout) la escritura va a la salida tal cual;
  con BGRX y BGRA, por una vista RGBA8 de los mismos bytes (sección
  siguiente).
- Antes estaba descartada «sin prueba». Ahora la prueba la hace la
  consola: el primer frame con generación cuyo generado no se dibuja
  (historial aún vacío) escribe la salida con Mako y además copia su
  imagen como antes a la salida libre del generado; se muestra la copia y
  el CPU compara las dos byte a byte (1 fila de cada 8, 2 MB a 1080p, una
  sola vez). Si coinciden, se usa desde ese momento; si no, se queda la
  copia para siempre. El volcado dice cuál de las dos.
- 3: con los cuatro texels iguales a c, el clamp al rango 2x2 deja la
  reconstrucción en c sean cuales sean las muestras, el contraste es 0
  (sin mezcla bilineal ni bordes) y el realce suma menos de 1 × (c − la
  media de los cuatro), un error de redondeo de precisión simple. La
  prueba nueva `test_one_colour_exact` lo recorre en precisión simple
  para los 256 valores, 21 niveles de nitidez, los 4 órdenes de la suma
  de la media y las 4 formas de `mix()` con y sin FMA: siempre el mismo
  byte, y a menos de una milésima de paso del color.

## Coste

- El shader rápido pasa de 5888 a 6656 bytes. En el camino completo, unas
  7 instrucciones más por pixel (4 comparaciones y un salto para el color
  único; 2 para la segunda escritura), frente a unas 220 del filtro.
- La comprobación: 2 MB leídos por el CPU una vez por partida.

## Estudiadas y descartadas

| Idea | Por qué no |
|---|---|
| Compilar Mako FP16 | Cambia píxeles: suma las muestras en media precisión. Además ese shader no tiene el tile ni los pesos por columna del FP32 |
| Saltar la suma del alfa cuando los cuatro alfas son iguales (el clamp lo deja igual) | Unas 9 operaciones; depende de que el compilador funda igual las sumas en dos formas distintas del código |
| Valores por cuadrado 2x2 (contraste, media, realce) en memoria compartida | A 1600x900 → 1080p hay 0,7 cuadrados por pixel: ahorra poco y triplica la memoria compartida del grupo (menos grupos a la vez) |
| La copia de la entrada del generador desde la salida pitch-linear (sin la imagen de Mako con generación) | La copia 2D filtrada desde una imagen pitch-linear ya salió rota (cada fila de un color); con un dibujo sería otro filtro |
| Dos binarios de Mako (con y sin segunda salida) | Ahorra 2 instrucciones por pixel a cambio de otro shader en memoria |

## Cómo medirlo

En el volcado del overlay, la línea nueva «upscaler:» dice si el escalador
está activo, el filtro (FP16 o FP32), de qué resolución a cuál, la última
pasada y si la salida del real la escribe Mako («stored by Mako (no
copy)») y el resultado de la comprobación («same bytes» o «DIFFERENT
(copy kept)»). Las líneas «upscaler docked/handheld» muestran los ajustes.
La línea de estado del overlay añade «, no copy». El tiempo de Mako puede
subir un poco (la segunda escritura está dentro de su medida), pero la
copia que se quitó no se medía y era más larga.

## Opciones y juegos BGRX/BGRA

Las dos formas de escribir la salida son opciones del overlay, en
«Optimisations», bajo «Mako writes the real frame itself (no copy)»:

| Opción | Clave del perfil | Qué hace |
|---|---|---|
| RGBA8 games | `opt_mako_direct` | Ventanas RGBA8: Mako escribe la salida del real tal cual |
| BGRX/BGRA games (RGBA8 view) | `opt_mako_direct_bgr` | Ventanas BGRX8 (154, Batman) y BGRA8 (155): Mako escribe por una vista RGBA8 de los mismos bytes, con los canales en orden B, G, R |

Las dos vienen encendidas. Apagadas, Mako copia su imagen como antes. Un
perfil guardado antes no las nombra, así que toma ese valor por defecto.

Por qué hace falta una vista: en deko3d, BGRX8 no tiene el permiso de
escrituras desde shader (`CanLoadStore`, bit 9 de `format_traits.inc`:
0x0D04 frente a 0x0F04 de RGBA8 y BGRA8). Los tres formatos son el mismo
formato de textura del hardware (A8R8G8B8, 4 bytes por texel) con otro
orden de canales al leer. Una imagen RGBA8 sobre la misma memoria, con el
mismo paso de fila, sí admite la escritura. Mako guarda en ella el pixel
como `v.bgra`: el byte 0 recibe el azul, el 1 el verde, el 2 el rojo y el
3 el alfa. Así queda cada byte donde BGRX y BGRA lo leen, y la conversión
a 8 bits es la misma que la de su imagen RGBA8 (mismo formato y mismos
valores, solo cambia el orden de los registros).

La comprobación de la consola es la misma: la referencia es la copia de
siempre (motor 2D, de la imagen RGBA8 de Mako a la salida en el formato
de la ventana). En BGRX el cuarto byte no se muestra, así que no entra en
la comparación; en BGRA sí. El resultado de cada forma se guarda aparte.

La comprobación también corre con Mako solo (sin generador): su primer
frame escribe la salida con Mako, hace además la copia de siempre y
muestra la copia. En una ventana RGBA8,
la imagen propia de Mako se libera en la siguiente reconstrucción, no al
momento, porque se usa en otro hilo.

Sobre Batman: las notas de entonces dicen que «las copias 2D de deko3d a
imágenes pitch-linear no se veían» y que Mako «provoca el fallo de
imagen». Lo que se describe (filas de un color, rayas) es lo que da la
copia 2D cuando *lee* de una imagen pitch-linear (la captura). La copia de
Mako lee de su propia imagen, que no es pitch-linear. Si en un juego BGRX
la copia 2D a la salida tampoco funcionara, la comprobación lo dirá:
«DIFFERENT (copy kept)».

Coste: el orden B, G, R son unas 3 instrucciones por pixel en la segunda
escritura (estimado: 2 selecciones y una comparación, frente a unas 220
del filtro). El shader rápido pasa de 6656 a 6912 bytes (medido).

## Cómo probarlo

1. Un juego RGBA8 (Burnout) y uno BGRX (Batman), con Mako y la
   generación activos.
2. Volcado del overlay: la línea «upscaler:» debe decir «stored by Mako
   (no copy)» o «stored by Mako through an RGBA8 view, B-G-R order (no
   copy)», y «same bytes, 1 row in 8 of a frame (used)».
3. Para comparar: apagar la opción en «Optimisations» y mirar el tiempo de
   Mako y el de GPU del Status Monitor.

## Cómo medir sin engañarse (después de la prueba en Burnout)

El primer volcado con el modo nuevo (Burnout en dock, 14:50) da: la
comprobación salió bien («same bytes»), Mako escribe la salida («no
copy») y la última pasada de Mako midió 9133 µs. Antes se había visto
7037 µs. Esa comparación no vale:

- «last pass» y «gen time» eran la última muestra, un solo frame.
- El tiempo de Mako es tiempo de reloj entre dos marcas de la GPU. La cola
  del plugin va con prioridad media, como la del juego, y la GPU reparte
  turnos entre las dos. Cuando la pasada de Mako (unos 7-9 ms) no cabe en
  su turno y el juego tiene trabajo en cola, el trabajo del juego entra en
  medio y se cuenta. En este volcado el juego iba a 55 FPS reales (x2 a
  110), con mucho más trabajo de GPU que a 30.
- Con la escritura directa, Mako hace una escritura más (8,3 MB a 1080p)
  dentro de su medida, y la copia que se quitó no se medía en ningún sitio.

Ahora el plugin publica medias de unos 128 frames reales (contadores 88 a
90, protocolo 6):

| Medida | Qué cubre |
|---|---|
| Mako | La pasada de Mako (marcas 0 a 1) |
| LSFG chain | La cadena (marcas 1 o 2 a 3), en los frames que se dibujan |
| Whole list («all» en el overlay) | Toda la lista del plugin, de su primera orden a la última (marcas 4 y 5 nuevas): Mako, LSFG y las copias |

La línea de Mako del overlay queda como «Mako from 1600x900, X ms, all Y
ms, no copy», y «Gen» pasa a ser la media de la cadena. Para comparar una
opción, hay que mirar «all» con ella encendida y apagada, quieto en el
mismo sitio y esperando unos segundos a que la media se asiente. Sigue
siendo tiempo de reloj, así que el trabajo del juego entra igual en las
dos medidas.

## Resultado en Burnout (dock, 23-12, 15:07)

Prueba del usuario, quieto en el mismo sitio, mirando «all» en el overlay:
12,4 ms por frame real con «RGBA8 games» activada y 17 ms con ella
apagada, unos 4,6 ms (un 27 %) menos con la escritura directa.

El volcado de las 15:07 se tomó con la opción apagada (42 FPS reales). Sus
medias: Mako 7463 µs, LSFG 6694 µs y lista entera 14903 µs. Según esas
medias, la copia en sí son unos 0,75 ms (14903 − 7463 − 6694); el resto
de la diferencia es tiempo de reloj. Lo más probable es que sea trabajo
del juego que entraba en medio de una lista más larga. Mako solo parece
más caro con la opción activada porque incluye la escritura de la salida;
lo que cuenta es «all». Queda activada por defecto.

## Quinta ronda: LSFG escribe su frame (direct out bajo el puente)

La prueba de Mako en Burnout confirmó en la consola que las escrituras
desde shader a las salidas RGBA8 del puente llegan byte a byte. Con eso,
el `direct_out` de renut (641), que bajo el puente no hacía nada, vuelve
a tener efecto: el último pase de LSFG («generate») escribe el frame
generado directamente en su salida, y el dibujo que lo copiaba después de
la cadena desaparece.

Se aplica cuando se cumple todo esto:

- La opción «RGBA8 games (Direct out 641)» está activada. Está en
  «Optimisations», bajo «LSFG writes its frame itself (no draw, same
  size)». Es `opt_direct_out` y viene encendida.
- La ventana es RGBA8 (formato 37). El pase escribe R, G, B, A en ese
  orden y una salida BGRX8 o BGRA8 los lee en otro. Ese orden no se puede
  cambiar dentro de los shaders de Lossless, así que en Batman sigue el
  dibujo.
- El generador tiene el tamaño de la ventana y el frame la llena entera:
  con Mako, o sin Mako cuando el juego dibuja toda la ventana. Entonces el
  dibujo leía y escribía cada texel en el mismo sitio, sin escalar. Pasa
  en portátil a 720p (Burnout, Sparking Zero). En dock con el generador a
  720p y la ventana a 1080p el dibujo escala, así que se queda.

Por qué es idéntico: a tamaño 1:1 el dibujo copia cada texel de la imagen
del generador a la salida. El pase «generate» es el único que escribe el
frame generado, y ningún pase lo lee: es una regla del grafo, que
`graph::validate` exige. Así que escribirlo en la salida en vez de en su
imagen no cambia nada de lo que leen los demás pases. Además se comprueba
en la consola, como con Mako.

La comprobación se hace una vez por partida, en el primer frame generado
que se muestra:

1. La cadena corre con la escritura directa: el frame queda en la salida.
2. Se repite solo el pase «generate», ahora en la imagen del generador.
   Cierra la cadena y no escribe nada más, así que lee lo mismo que la
   primera vez. Lo garantiza `order::generate_tail`, con un test en el PC
   para todas las cadenas x2 (las dos redes, flujo 1/1, 1/2 y 1/4).
3. Esa imagen se dibuja como siempre en una imagen gemela de la salida:
   mismo formato, mismo paso de fila y memoria sin caché de CPU, como la
   del puente. Son 3,5 MiB a 720p y se liberan al terminar.
4. La CPU compara la salida con la gemela, todos los bytes de 1 fila de
   cada 8. Si son iguales, se usa desde entonces y ese frame se muestra.
   Si no, no se usa nunca y ese frame muestra solo el real, porque la
   salida tiene la escritura nueva y no el dibujo.

Si no hay memoria para la gemela, no se comprueba y sigue el dibujo.

Ahorro (estimado, no medido): el dibujo leía 3,7 MB y escribía 3,7 MB por
frame generado a 720p. Son 7,4 MB por frame y, a x2 con 60 generados por
segundo, unos 440 MB/s menos de memoria. Lo que ahorra en tiempo de GPU
se verá en «all».

Cómo probarlo:

1. En portátil, un juego RGBA8 con el generador a 720p (Burnout o
   Sparking Zero).
2. En el volcado del overlay deben salir dos cosas:
   - «generated frame's output: stored by LSFG's last pass (no draw)»;
   - «LSFG's own store against the draw: same bytes, 1 row in 8 of a
     frame (used)».

   Si dice «drawn (...)», el paréntesis explica por qué no se aplica.
3. Sin Mako, la última línea del overlay es «All X ms, frame stored by
   LSFG (no draw)». Con Mako, «all» sigue en la línea de Mako. Para
   comparar, mira «all», apaga la opción y vuelve a mirar, quieto en el
   mismo sitio.

La imagen propia del frame generado (3,5 MiB a 720p) sigue reservada. La
necesitan la comprobación y el dibujo si se apaga la opción.

# Sexta ronda: Mako con menos trabajo por grupo, y tres de LSFG (24-12)

Se pidieron 20 de LSFG y 20 de Mako, idénticas píxel a píxel. Salen 13 de
Mako y 3 de LSFG. Las de LSFG ahorran microsegundos: en la cadena no queda
nada grande que quitar sin tocar los shaders de Lossless (ver las
descartadas).

## Cómo se comprobó que Mako da los mismos bits

- Un intérprete del código final de uam (el IR de nouveau después de
  todas sus pasadas, con `UAM_DEBUG=64`) ejecuta el shader de antes y el
  nuevo invocación por invocación. Modela la memoria compartida, la
  barrera, el voto del warp y las lecturas de textura: filtro bilineal con
  8 bits de fracción, `texelFetch` como byte/255 y 0 fuera de la imagen.
- Se validó contra una versión en C++ de la misma matemática: solo
  difieren los redondeos de las sumas fusionadas, como mucho 9,4e-05.
- 16 casos: 720p, 900p, 540p y 768p a 1080p; 1080p 1:1; recorte dentro de
  una textura mayor; reducción 1080p a 720p; tamaños impares; x6;
  diminuto; 2x2 a 17x13; 1x1 a 9x9; recorte desplazado con umbral plano
  alto; reducción 4:1; ancho 2047; ancho 2100 (más allá de la tabla).
- Cada caso con fuente de alfa variable y opaca, y con dos respuestas del
  voto del warp: siempre falso, y el voto exacto de cada warp de 32.
- Se comparan los bits de cada float guardado (también +0 y −0), los bytes
  RGBA8, cuántas veces se escribe cada pixel y, por pixel, las coordenadas
  de las 8 muestras filtradas.
- Resultado: los 64 recorridos, idénticos.
- El binario que sale de la compilación del proyecto es, byte a byte, el
  comprobado.

## Mako: 13 optimizaciones

| # | Optimización | Ahorro |
|---|---|---|
| 1 | El CPU calcula, para cada columna y cada fila de grupos, el primer texel del tile y cuántos texels abarca (uniform binding 1, 16 bytes por entrada). Se sube solo cuando cambian los parámetros, junto con ellos | El preámbulo baja de 104 a 38 instrucciones de warp por grupo |
| 2 | El tile guarda cada texel ya limitado al recorte: los 4 texels de un pixel son siempre el suyo, el siguiente, el de debajo y el de al lado de ese | Sin clamps ni índices por pixel en el camino del tile |
| 3 | Texel base y fracción por columna y por fila, una vez por grupo | Antes, cada pixel los calculaba para los dos ejes |
| 4 | Posición en el tile por columna y por fila, las filas ya multiplicadas por 12 | Una suma por pixel |
| 5 | Coordenadas de las 8 muestras filtradas (clamp y escala) por columna y por fila | 6 lecturas de memoria compartida en vez de unas 28 operaciones por pixel |
| 6 | La mezcla bilineal contra el ringing y la atenuación de la ganancia solo donde `ringingRisk` es mayor que 0 (`mix(x, y, 0)` es x y `mix(1, 0,55, 0)` es 1) | Unas 25 operaciones por pixel donde no hay contraste |
| 7 | Sin clamp del alfa guardado: está entre los alfas de dos texels (las fuentes son RGBA8, BGRX8 o BGRA8 unorm) y la salida rgba8 lo limita igual | 1 o 2 operaciones por pixel |
| 8 | Las columnas y las filas las calculan 16 invocaciones de un solo warp, sin ramas | Sin divergencia ni un segundo warp ocupado |
| 9 | Sin sumar `out_origin` a cada escritura (siempre es 0) | 2 sumas por pixel |
| 10 | Tile por canal (5 arrays de float en vez de un vec4 por texel): menos conflictos de bancos en la memoria compartida | Ciclos de memoria compartida por grupo: 156→106 (720p a 1080p), 188→136 (900p), 152→104 (540p) |
| 11 | Las coordenadas de lectura de un pixel que no cabe en el tile, solo en ese pixel | Ninguna en el camino del tile |
| 12 | Si todos los pixels de un warp tienen sus 4 alfas iguales (voto del warp, así el warp sigue un solo camino), no se suman los alfas: `clamp(x, m, m)` es m sea cual sea x | Unas 16 operaciones por pixel; registros de 55 a 54 |
| 13 | La rama del umbral plano usa la fracción por columna y por fila | Sin recalcularla |

Totales del intérprete, de antes a ahora:

| Caso | Instrucciones por pixel | Instrucciones de warp por grupo, alfa variable | Por grupo, opaca |
|---|---|---|---|
| 720p a 1080p | 389,9 → 304,6 (−21,9 %) | 950 → 780 (−17,9 %) | 934 → 750 (−19,7 %) |
| 900p a 1080p | 347,6 → 276,0 (−20,6 %) | 940 → 796 (−15,3 %) | 935 → 770 (−17,6 %) |
| 540p a 1080p | 372,5 → 286,6 (−23,1 %) | 903 → 730 (−19,2 %) | 876 → 693 (−20,9 %) |
| 768p a 1080p | 322,1 → 256,6 (−20,3 %) | 884 → 746 (−15,6 %) | 879 → 723 (−17,7 %) |
| 1080p 1:1 | 404,4 → 319,3 (−21,0 %) | 1030 → 859 (−16,6 %) | 1009 → 826 (−18,2 %) |
| Reducción 4:1 | 420,4 → 363,4 (−13,6 %) | 1101 → 980 (−11,0 %) | 1084 → 946 (−12,7 %) |

En la reducción 4:1 gana menos porque muchos pixels no caben en el tile y
leen sus texels ellos mismos (como antes).

Coste: 4 KiB más de uniformes (la tabla) y 256 bytes más de memoria
compartida por grupo (3584 B). La ocupación sigue en 18 grupos por SM,
porque la limitan los registros. El binario pasa de 6656 a 7168 bytes. Se
leen un 0,3 % más de texels, porque el tile se llena entero con los
bordes repetidos.

Lo que eso es en tiempo no está medido en la consola. Si a Mako lo limita
la emisión de instrucciones, sería del orden de un 15-20 % menos (en
Burnout en dock, 1600x900 a 1080p, Mako medía unos 7,5 ms).

## La emisión doble del compilador de Mako

Mako se compila con el uam 1.1.0 de devkitPro, que emite parejas de
instrucciones en el mismo ciclo. El fork de uam que compila la cadena de
LSFG (c0d76aa) añadió dos comprobaciones a esas parejas (8124659) y al
día siguiente quitó la emisión doble. Así que se compiló Mako con un uam
1.1.0 que informa de cada pareja que emite:

- El binario de antes tiene 22 parejas. En 6, la segunda instrucción
  escribe un registro que lee la primera. El nuevo tiene 40 y 16.
- En todas esas, la segunda es una lectura de textura o una conversión.
  Escribe su resultado muchos ciclos después de emitirse, cuando la
  primera (una ALU de latencia fija) ya leyó sus operandos. Es el mismo
  tipo de pareja que lleva el binario que ya funciona en la consola.
- Ninguna pareja, en ninguno de los dos, lee dos constantes (la otra
  comprobación del fork).

## LSFG: 3 optimizaciones

| # | Optimización | Ahorro |
|---|---|---|
| 1 | Una marca de tiempo menos: justo después de la del inicio de la lista se escribía otra en el mismo punto (el inicio de Mako con Mako, el de la cadena sin Mako). Ahora se lee la del inicio de la lista | 1 escritura de informe por frame |
| 2 | Con «Direct out 641» actuando y nada detrás de la cadena (ni dibujo ni copia de la imagen de Mako), la cadena no lleva barrera propia: la última de la lista ya espera a todo, y su marca es el final de la cadena | 1 espera de GPU libre por frame generado en ese modo |
| 3 | Con Mako escribiendo en la entrada del generador, la cadena empieza con la espera de entre olas (el `WaitForIdle` del 3D, la misma que separa sus olas) y no con la del host (`SetReference` de `DkBarrier_Full` y el corte de la precarga de comandos) | 1 espera del host y 1 corte de la precarga por frame |

Por qué son idénticas: ninguna cambia un dato ni el orden de una lectura
respecto a su escritura. La 2 deja la espera a la barrera final, que ya
estaba. La 3 usa entre Mako y la cadena la misma espera que la cadena usa
entre dos dispatches de compute, y la caché de texturas no puede tener la
entrada vieja porque nada la muestreó en ese envío.

Cambio en las medidas: «Mako» va ahora de la marca del inicio de la lista
a la del final de Mako, y «Gen» sin Mako desde la del inicio de la lista.
Con «Direct out 641» actuando, «Gen» termina en la marca del final de la
lista.

## Estudiadas y descartadas

| Idea | Por qué no |
|---|---|
| Emisión doble en los shaders de LSFG (con las comprobaciones de 8124659) | El autor del fork la quitó un día después de añadirlas. Sin saber por qué, no se puede probar que da los mismos valores en la consola, y obliga a preparar de nuevo |
| `textureSize` como constante en los 25 shaders de LSFG | Mismos enteros, pero hay que cambiar la traducción, la versión de la caché y volver a preparar, para quitar una consulta de textura por dispatch: del orden de 10 µs por frame |
| Liberar la imagen propia del frame generado con «Direct out 641» (3,5 MiB a 720p) | La necesitan la comprobación y el dibujo si se apaga la opción; el direct out se queda como está |
| Tabla de columnas y filas de Mako calculada en la GPU una sola vez (un pase cuando cambian los parámetros) | Ahorraría unas 40 de unas 750 instrucciones de warp por grupo (un 5 %). Las lecturas de un storage buffer salen escalares y con direcciones de 64 bits, y hace falta otro pase, otro buffer y otra barrera. Es la siguiente candidata |
| Luma calculada en el pixel en vez de leída del tile | 12 operaciones por pixel a cambio de 4 lecturas de memoria compartida |
| Llenado del tile desenrollado | Medido: 779 instrucciones de warp por grupo contra 750 |
| Saltar la suma del alfa sin voto del warp | Sube los registros a 84: de 36 a 23 warps por SM |
| Columnas en un warp y filas en otro | 200 instrucciones de warp por grupo contra 58: se comía el ahorro |

## Cómo medirlo

Mira «Mako» y «all» en el overlay, quieto en el mismo sitio, con esta
versión y con la anterior (las medias son de unos 128 frames reales).
Mako tiene que dar la misma imagen.

# Un cuadro a la vez (`opt_one_frame`)

Con memoria de sobra el puente tiene dos huecos: el present del juego no
espera a la generación del frame anterior, pero entre ese present y la
pantalla hay hasta dos frames. Con `opt_one_frame` («One frame at a
time» en «Optimisations») el puente se queda en un hueco aunque quepan dos.
Viene apagada. Se puede cambiar con el juego en marcha: el puente se rehace.

Medido en consola con Pokémon Espada en dock (OLED, 1785/921/1600, juego a
30, x2, generador a 540, flujo 1/4, el jugador quieto, 0 pares tarde en los
últimos 60 s). Es una sola medida de cada caso, con dos compilaciones de otra
rama; la segunda es la que añadió la opción:

| | Dos huecos | Un hueco |
|---|---|---|
| Desvío del ritmo (RMS) | 5,9 ms | 1,0 ms |
| Del present del juego a la pantalla | 147,5 ms | 81,3 ms |
| Mediana del «longest» de cada segundo | 52 ms | 36 ms |

El coste: el present del juego espera a la generación, y sin margen de GPU se
pierden pares. Medido en la misma partida con esta rama y el PR 1 juntos
(Espada en dock, 1785/921/2133, flujo 1/2, en bici con turbo por el mismo
recorrido, un volcado de cada caso):

| | Dos huecos | Un hueco |
|---|---|---|
| Desvío del ritmo (RMS, últimos 2 s) | 4,9 ms | 0,6 ms |
| Del present del juego a la pantalla | 133,6 ms | 110,8 ms |
| Mediana del «longest» de cada segundo | 50 ms | 38 ms |
| Pares tarde en 60 s, sin contar las cargas | 0 | 41 |
| Segundos con menos de 30 reales, sin contar las cargas | 0 | 9 |

Los 41 pares caen en tres tramos de 6 a 7 segundos, y el jugador notó que una
parte del recorrido sufría. Por eso viene apagada: sirve con margen de GPU.
Sin medir: portátil y otros juegos.

# El generado ampliado una sola vez (`opt_scale_once`)

Con el generador menor que la ventana, el frame generado se escribía dos veces
a tamaño de ventana: un dibujo que lo amplía a la salida del puente y una
copia de NVN de esa salida a la ventana. Con `opt_scale_once` («LSFG: Scale
generated frame once» en «Optimizations», encendida por defecto desde el
2026-12-29) el último pase
de LSFG guarda en una imagen por bloques del tamaño del generador, compartida
entre NVN y deko3d, y la copia filtrada de NVN la amplía en la ventana.

- Actúa en ventanas RGBA8 y RGBA8 sRGB, con el generador menor que la ventana
  y el juego dibujándola entera. En los demás casos sigue el dibujo.
- Dónde pone NVN cada píxel se comprueba al construir: escribe unas franjas
  con la CPU y se buscan en memoria. Si no coincide con una sola altura de
  bloque, se usa el dibujo y el volcado dice «refused».
- El filtro es el de la copia de NVN: la imagen generada no es idéntica bit a
  bit a la de antes.
- Sin Mako no se hace la salida a tamaño de ventana. A 1080p con el generador
  a 540, un hueco baja de unos 17 a 11 MB.
- Lo que ahorran esta opción y la forma ligera no se gasta en un segundo hueco
  del puente (`spared_bytes`): solo lo hay si cabía sin contarlo, o con
  `opt_two_frames`. Con dos cuadros en vuelo el juego se adelanta más a su
  dibujo (en el simulador, con 15 ms de CPU, de 3,4 a 6,3 ms) y lo que se ve
  llega más tarde (de 46 a 61 ms).

Medido en consola con Pokémon Espada (dock, 1785/921/2133, generador a 540,
flujo 1/2, en bici con turbo por el mismo recorrido, `opt_one_frame`
encendida, la misma compilación y sesión, un volcado de cada caso):

| | Apagada | Encendida |
|---|---|---|
| Pares tarde en 60 s, sin contar las cargas | 28 | 1 |
| Segundos con menos de 30 reales, sin contar las cargas | 7 | 0 |
| Lista de GPU del plugin por frame real | 7,8 ms | 5,1 ms |
| Espera a la generación | 13,2 ms | 7,9 ms |
| Del present del juego a la pantalla | 121,0 ms | 108,3 ms |

Esas medidas son de otra rama con el mismo cambio. Esta, junto con el PR 1 y
con las dos opciones encendidas, repite el resultado en el mismo recorrido: 1
par tarde en 60 s sin contar las cargas, 0 segundos con menos de 30 reales,
5,0 ms de lista de GPU y 115,3 ms del present a la pantalla. Sin medir:
portátil y otros juegos.

# Sitio para dos cuadros (`opt_two_frames`)

El puente solo hacía su segundo hueco con lo que le sobrara al pool del
plugin, sin pedirle nada más al juego. Donde no sobra, cada present del juego
espera a que termine la generación del frame anterior: su hilo se para aunque
la GPU tenga tiempo libre. Con `opt_two_frames` («Room for two frames»,
apagada por defecto) el plugin le pide al juego lo que falta para ese hueco.

- Solo si al juego le quedan además 24 MB suyos; si no, no toma nada y se
  queda en un hueco. A un juego que se cierra cuando su asignador no puede dar
  memoria no se le pide.
- A 1080p sin Mako son unos 20 MB más, encendida desde que abre el juego. Si
  se enciende con el juego en marcha son unos 36, porque el hueco viejo no
  sirve para el puente nuevo: mejor guardarla en el perfil y reabrir.
- Apagarla en marcha no devuelve la memoria: vuelve a un hueco al reabrir el
  juego, o en el momento con «One frame at a time», que manda sobre esta.
- No cambia ningún píxel. Hay un frame más entre el present y la pantalla.

Burnout Paradise en dock (120 Hz, x2, generador a 720, flujo 1/4, sin Mako),
del volcado del 24 de diciembre a las 14:06, con un hueco: 19,2 ms entre
frames reales, 9,4 de ellos con el hilo del juego parado (7,7 esperando a la
generación), y solo 40 de 105 frames a 2 refrescos justos. El 23, antes de
unir ningún PR, ya eran 12,1 ms de 18.

Un modelo ajustado a ese volcado da, con dos huecos, entre 54 y 60 reales (51
a 56 con uno) y de 16 a 22 ms más hasta la pantalla. En cuatro de los cinco
ajustes quedan de 88 a 102 frames de cada 105 a 2 refrescos (44 a 67 con uno).
En el quinto empeora, de 99 a 81, aunque ese no reproduce el ritmo desparejo
del volcado. Es un modelo: sin medir en consola.

# Ventana compartida (`window_textures = shared`)

Con `window_textures = off` la ventana son las 3 texturas del juego, y las tres
hacen falta: una en pantalla y dos para el par (generado y real). El juego
dibuja en una de ellas, así que cada frame suyo espera a que la pantalla suelte
una, cosa que solo pasa en un refresco. La GPU se para ahí aunque tenga tiempo.

Con `shared` el juego dibuja siempre en su primera textura, que sale de la
ventana; la ventana son sus otras dos y una nueva del plugin. El siguiente
frame del juego empieza en cuanto el par está presentado.

- Memoria: la textura nueva (8,5 MB a 1080p) la paga la copia del frame a
  tamaño completo, que deja de hacer falta: el frame real va a la ventana
  directo desde la textura del juego, y NVN la reduce él mismo a la entrada del
  generador. Solo con `opt_scale_once` y sin Mako; si no, la copia se queda y
  son 8,5 MB más.
- Cuando el juego va sobrado, su frame se retiene un refresco más, como hasta
  ahora (`policy::StartHold`): soltarlo antes solo leería el mando antes, sin
  más cuadros. Se suelta en cuanto el par no llega con 3 ms de margen.
- Las copias siguen el recorte del juego. Splatoon 2 en portátil no rehace su
  ventana de 1080p: enseña 1280x720 de ella. La entrada del generador es ese
  recorte y el generado se escala sobre él, con las mismas imágenes y la misma
  memoria que en dock. Sin la ventana compartida, un recorte necesita dos
  imágenes del tamaño de la ventana (16 MB a 1080p).
- Si la textura nueva no cabe, la ventana se queda como la del juego.
- El frame real es el mismo byte a byte. La entrada del generador la reduce el
  filtro de NVN en vez del blit de deko3d: el generado puede variar en algún
  píxel. Por eso no es una de las optimizaciones idénticas y solo se enciende
  a mano, en el perfil de cada juego.

Splatoon 2 en dock (120 Hz, GPU a 998 MHz, RAM a 2400), volcado del 24 de
diciembre a las 17:21, escena cargada: 80 de 80 frames a 3 refrescos justos
(40,0 reales), con la GPU al 75 %. De los 25,0 ms de cada frame, 15,2 son la
GPU del juego, 1,8 la generación y 5,4 esperar a la pantalla. Un modelo que
reproduce ese volcado da 50 a 55 reales con la ventana compartida; no llega a
60 porque a esa escena no le caben 16,7 ms. Es un modelo: sin medir en consola.

# Empezar el cuadro siguiente antes (`opt_early_start`)

Con la ventana compartida el juego no recupera su textura hasta que el par de su
último cuadro ha salido. Si va justo de tiempo, todo va en fila: lo que el juego
prepara en la CPU, su dibujo en la GPU y la generación. Y mientras el juego
prepara, la GPU no tiene nada que hacer.

Super Mario Odyssey en dock (120 Hz, GPU a 768 MHz), volcado del 26 de diciembre:
21,2 ms por cuadro, de los que 4,5 son del juego en la CPU, 11,7 de su dibujo y
3,5 de la generación. 48 reales con la GPU al 80 %.

Con la opción, el juego recupera su textura en cuanto su último cuadro está
dibujado y copiado para el generador, y prepara el siguiente mientras la GPU
genera.

- El cuadro real se copia a la ventana desde la textura en la que el juego va a
  dibujar. Por eso el par sale antes de lo siguiente que el juego mande a la GPU
  (`settle`): sus comandos, un fence, vaciar la cola, presentar, cambiar el
  recorte o deshacer la ventana, desde el hilo que sea. Si los comandos van a
  otra cola, se espera además a que las copias acaben.
- Solo cuando sus cuadros no caben en los refrescos del par, por la media
  (`policy::StartHold::behind`): desde que sobran menos de 1,5 ms hasta que
  vuelven a sobrar 3. Si caben, todo va como sin la opción: adelantar solo haría
  que la imagen llegara más tarde (de 8 a 11 ms).
- Las mismas copias y la misma generación, en otro momento: ni un píxel cambia,
  ni un cuadro generado más, ni memoria.
- Apagada de fábrica. En el overlay, Pacing and latency, "Start next frame
  early". Sin `window_textures = shared` no hace nada.

| Juego, por cuadro (modelo)      | Sin la opción             | Con ella                  |
|---------------------------------|---------------------------|---------------------------|
| GPU 11,4 ms, CPU 4,4 (volcado)  | 48,7 reales, GPU al 76 %  | 57,9 reales, GPU al 91 %  |
| GPU 12,2 ms, CPU 4,5            | 46,6 reales, GPU al 77 %  | 55,1 reales, GPU al 91 %  |
| GPU 15 ms, CPU 5                | 40,4 reales, GPU al 78 %  | 46,6 reales, GPU al 90 %  |
| GPU 8 ms, CPU 4,5               | 58,1 reales, 25 ms        | 60,0 reales, 36 ms        |
| GPU 6,5 ms, CPU 4,5             | 60,0 reales, 29 ms        | igual                     |

Los ms de las dos últimas filas son del present del juego a la pantalla; en las
tres primeras la opción añade de 1 a 2.

Es un modelo, sin medir en consola: el código real de los enganches y del
presentador con el reloj, la GPU y la pantalla simulados. En él, 200 partidas al
azar (dock, recortes, ventanas nuevas, ajustes, vídeos, pausas, otros hilos, dos
colas y la GPU colgada) no pisan una sola imagen antes de copiarla, y quitando
cualquiera de las esperas de `settle` sí. Con la opción apagada, las llamadas a
NVN son las mismas, en el mismo orden y momento, que en `be38240`.

La GPU no pasa del 91 % en el modelo porque el par sale con el primer envío del
juego, no en cuanto está generado. Sacarlo antes pediría otro hilo usando la cola
del juego, que NVN no protege: no se hace.

# Un juego que manda su cuadro antes de pedir la textura (`policy::SendsFirst`)

Sonic Frontiers en ventana compartida (720p, 60 Hz, GPU a 768 MHz), volcado del
27 de diciembre: 23,4 reales con la GPU al 73 %, con las opciones y sin ellas.
De 42,8 ms por cuadro, su hilo pasa 25,7 esperando a la GPU, y la GPU unos 11
sin trabajo. Dos frenos, los dos del plugin:

1. **La señal de su textura anterior.** Frontiers espera en la CPU la señal que
   le dio su último `nvnWindowAcquireTexture` (está en la lista «Sync Wait» de
   FPSLocker), pero después de presentar. En NVN esa señal es la pantalla
   soltando la textura, antes de que ese cuadro se dibuje. Con la ventana del
   plugin es una valla en la cola del juego, detrás de lo que ya había mandado:
   para él, casi todo el cuadro. `acquire_wait` solo cubría la espera hasta el
   present. Ahora, en una ventana compartida, responde también después, hasta que
   el juego vuelve a pedir textura con ella o le pone una valla suya. Lo que el
   juego sabe entonces es lo mismo que con la señal de la pantalla: el cuadro
   anterior a ese ya está hecho en la GPU.
2. **El orden en la cola.** Manda unas 22 listas de golpe, pide la textura, manda
   la última y presenta. Las copias del par anterior quedaban detrás de esas
   listas, un cuadro entero de GPU más tarde. Ahora el par sale antes que la
   primera. Quitar solo el primer freno empeora (21,8 en el modelo).

Solo con ventana compartida y tras ocho cuadros seguidos en que el juego mande
más listas antes de pedir la textura que después. Los otros tres juegos que la
comparten (Splatoon 2, Tears of the Kingdom, Mario Odyssey) la piden primero:
«polls 0.0» en sus volcados. No es una opción: es un fallo corregido. Las mismas
copias y la misma generación; ni un píxel cambia, ni memoria.

| Frontiers, por cuadro (modelo) | Antes                      | Ahora                      |
|--------------------------------|----------------------------|----------------------------|
| GPU 28,3 ms, CPU 11 (volcado)  | 24,2 reales, GPU al 75 %   | 30,0 reales, GPU al 94 %   |
| GPU 25 ms, CPU 11              | 26,2 reales, GPU al 73 %   | 30,0 reales, GPU al 84 %   |
| GPU 32 ms, CPU 11              | 22,2 reales, GPU al 77 %   | 27,9 reales, GPU al 97 %   |
| GPU 36 ms, CPU 11              | 20,4 reales, GPU al 79 %   | 25,1 reales, GPU al 98 %   |
| GPU 14 ms, CPU 11              | 30,0 reales                | igual, el mismo retardo    |

Es un modelo, sin medir en consola. Antes de cambiar nada repite el volcado
(24,2 reales, GPU al 76 %, 22 consultas y ninguna espera de la captura; en la
consola 23,4, 73 %, 23 y ninguna). Que la espera sea la de esa señal se deduce de
la lista de FPSLocker y del volcado; si fuera una valla propia del final de su
cuadro, la ganancia sería de 0 a 3 cuadros (24,0 en vez de 23,7 en esa escena, y
en dos combinaciones con 18 ms de CPU, hasta 1,6 menos). En el volcado, `game
sync waits` por encima de 0 la confirma.

# Generar en cuanto el cuadro está dibujado (`opt_start_at_once`)

El hilo del juego lanzaba la generación desde su siguiente llamada a NVN con la
copia del cuadro ya hecha. Un juego que manda su cuadro de golpe no hace ninguna
hasta tener listo el siguiente.

Sonic Colors en dock (1080p, 120 Hz, GPU a 998 MHz, un hueco), volcado del 28 de
diciembre: 56,6 reales con la GPU al 73 %. Presenta, tarda 7,1 ms en volver a
llamar, y solo entonces sale la generación, junto con su cuadro nuevo: a medias
con él tarda 10,0 ms en vez de 4,8, y el present siguiente la espera. 7,1 + 0,6 +
10,0 = los 17,7 ms de cada cuadro, con un refresco doble de 16,7.

Con la opción («Generate at once», apagada de fábrica) el hilo del plugin
espera la copia y manda la generación justo detrás.

- Solo la generación, que va por el canal del plugin. Los presents siguen en el
  hilo del juego.
- El cuadro en vuelo es de un hilo o del otro, nunca de los dos (`Starter`). Si el
  juego llama antes de que el hilo despierte, lo recupera y todo va como sin la
  opción. Ninguna señal se vuelve a poner con el hilo esperándola.
- El hilo pasa a poder usar todos los núcleos del juego y un punto más de prioridad
  que el que presenta, solo para esto; al construir vuelve a la de siempre.
- Las mismas copias y la misma generación: ni un píxel cambia, ni un cuadro
  generado más, ni memoria.
- En una ventana compartida casi no actúa: el juego pide su textura al presentar,
  y ahí el plugin ya espera la generación.

## El juego no puede adelantarse a su último dibujo

El juego espera desde la CPU a la señal de su acquire, y el plugin la da por buena
con la textura libre (`acquire_wait`), aunque la GPU siga con su último cuadro. Las
versiones de la opción, el 28 de diciembre, con la GPU a 844 y la CPU a 1326:

1. **12:58, sin esperar.** 60,4 reales, y el escenario de Sonic Colors en astillas,
   también en los cuadros reales y con el marcador entero: lo roto es lo que dibuja
   el juego. Lo más probable es que reescriba memoria que la GPU aún lee.
2. **13:35, esperando a todo.** Sin noticia de más astillas, pero CPU y GPU se turnan:
   8,6 ms de espera y unos 7,9 de trabajo del juego. Donde su CPU tarda el doble, 40
   reales con la GPU al 50 %.
3. **13:48, adelantándose hasta 2 ms.** Fallo de la GPU a los 73 s de abrir el juego
   (2520-0000 y, detrás, 2162-0001; en `/atmosphere/erpt_reports`, sin informe en
   `crash_reports`). El único en los 567 informes de tres días. Los 2 ms salían del
   modelo, que da unos 3 de adelanto sin la opción: nunca se midió en la consola.
4. **13:56.** Sin adelanto. La espera es solo del dibujo del juego, con una valla justo
   detrás de sus últimos comandos (`note_commands`), no detrás de las copias del plugin
   (el par, el hueco en la pantalla y la captura).

| Modelo                             | Sin la opción | Con ella (13:56) |
|------------------------------------|---------------|------------------|
| Dibujo 7,8 ms, CPU 7,1             | 60,0 reales   | 60,0 reales      |
| Dibujo 7,8 ms, CPU 12              | 50,8          | 50,4             |
| Dibujo 7,8 ms, CPU 15              | 44,1          | 43,8             |
| Lo mismo, GPU a 844 y CPU a 2091   | 58,2          | 57,7             |
| Lo mismo, GPU a 998 y CPU a 2091   | 60,0          | 60,0             |
| Volcado de las 12:40 (998 y 2091)  | 57,2          | 60,0             |

Lo que ganaba en este juego era casi todo ese adelanto. Sin él queda igual que sin la
opción, salvo donde su CPU y su dibujo suman poco menos de los dos refrescos: aquí lo
que decide es el reloj de la CPU.

Es un modelo, sin medir en consola: el código real con el reloj, la GPU y la
pantalla simulados, que sin la opción da 57,1 reales, 9,3 ms de generación y 42,4 a la
pantalla (en la consola 56,6, 10,0 y 41,5). Si el hilo despertara 3 ms tarde daría
lo mismo; 5 ms tarde, 54,4. En el volcado, `latency` dice quién lanzó la última
generación y `game waits` lo que el juego espera a su último cuadro.

La RAM no se ha variado (2400).

# La forma ligera de LSFG (`opt_light`)

Encendida de fábrica desde el 2026-12-29, a petición del usuario. Vista en consola ese día en
Sonic Frontiers (1,39 ms a 1152x648). En el overlay: **Advanced** → **Image quality** → «Light form».

## Qué hace

Es la idea de renut (port 1210). La cadena termina en el campo de movimiento: no se ejecutan `generate`, los `delta` ni
los primeros pasos de `alpha` y `gamma`. El generado es un dibujo (`shaders/lsfg/light.frag`) que mezcla los dos reales
siguiendo ese campo. **La imagen no es la de la cadena entera.**

Se dejan fuera 3 pasos con flujo 1/4, 2 con 1/2 y 1 con 1/1, uno menos que renut (`backend::light`). Con los suyos se
perdían los movimientos muy rápidos: hasta 1,45 dB menos que la cadena entera en algunos vídeos.

## Medido en PC

Los shaders de LSFG en una GPU de la misma familia (Quadro M3000M), con vídeos del usuario y el cuadro real de en medio
como referencia. Media de PSNR en dB y ms de GPU:

| Ajuste | Vídeos | Cadena entera | Forma ligera | GPU |
|---|---|---|---|---|
| 1/4, 720 líneas, movimiento rápido | 12 | 19,59 | 19,77 | 1,77 a 0,83 |
| 1/4, 720 líneas, otros | 12 | 27,79 | 27,94 | |
| 1/2, 720 líneas | 24 | 27,92 | 28,10 | 2,2 a 1,2 |
| 1/1, 720 líneas | 12 | 27,47 | 27,67 | 3,56 a 2,24 |
| 1/4, 540 líneas | 24 | 24,74 | 24,88 | |
| 9/25, 360 líneas | 24 | 24,15 | 24,24 | |
| Red Quality, 1/4, 720 líneas | 24 | 27,25 | 27,45 | 3,44 a 1,48 |

Son medias: en un vídeo suelto puede salir peor. El PSNR tampoco dice cómo se ve el borde de algo que pasa por delante.

## El juego no se adelanta más que antes

Con menos trabajo del plugin, el present vuelve antes y el juego prepara el cuadro siguiente con más parte del anterior
aún por dibujar. En Sonic Colors eso rompió los vértices (sección anterior). Por eso, en un juego con ventana propia que
espera en la CPU la señal de su acquire, `acquire_wait` espera además a que termine su último cuadro, como mucho 5/4 de
lo que tarda la forma ligera y nunca más de 4 ms (`policy::light_hold_ns`): más o menos lo que ahorra. Con dos huecos en el puente no se espera: ahí el present no
aguardaba a la generación, y la espera solo quitaba fps (de 60,0 a 52,2 con 15 ms de CPU).

En el simulador, con `presenter.cpp` entero, la cadena de 3,1 a 1,46 ms:

| GPU y CPU del juego | Reales antes | Reales ahora | Adelanto antes | Adelanto ahora |
|---|---|---|---|---|
| 9 y 15 ms | 44,1 | 45,2 | 4,4 ms | 3,4 ms |
| 9 y 12 ms | 50,8 | 52,3 | 4,4 ms | 3,4 ms |
| 11 y 11 ms | 53,6 | 55,2 | 6,5 ms | 5,4 ms |
| 12 y 7 ms | 59,1 | 60,0 | 7,5 ms | 3,8 ms |
| 14 y 7 ms | 52,9 | 57,9 | 9,4 ms | 8,4 ms |
| 16 y 7 ms | 47,8 | 51,9 | 11,5 ms | 10,4 ms |

Con ventana compartida (cadena de 3,35 a 1,58 ms): a 120 Hz, con 14 ms de GPU y 9 de CPU, de 55,8 a 60,0 reales; con 33
y 11, de 27,1 a 28,0. A 60 Hz, donde ya daba 30, sigue en 30.

Con la comprobación A/B en marcha se usa la cadena entera, que es la que compara.

# La lista de la cadena, grabada una vez (`opt_recorded`)

Encendida de fábrica desde el 2026-12-29. Sin probar en consola. Cada fase se graba la primera vez en un búfer propio de
4 KB y después se llama (`dkCmdBufCallList`). Las órdenes son las mismas, y la imagen también. Ahorra CPU: grabar y enviar
la cadena entera costaba unos 0,2 ms por cuadro, y con la forma ligera ya son menos pases, así que se notará poco. Solo
graba si quedan memoria libre y margen, porque deko3d cierra el juego cuando no la consigue.

# El flujo por debajo de 512 líneas (`policy::flow_fraction`)

Con flujo 1/4 el generador no bajaba de 512 líneas. Ahora el flujo pasa a una fracción que cabe (27/100 a 480 líneas,
9/25 a 360) y la altura elegida se respeta. Sirve cuando falta memoria o GPU.

# Mako y FSR 1 bajando por columnas (`shaders/upscale/walk.glsl`)

Sustituye a la tabla de grupos y al bloque de texels compartidos de Mako y de FSR 1, y a sus formas con «Smooth edges».

## Qué hace

- Cada invocación baja por una columna de la salida a lo largo de 32 filas del recorte. Un píxel usa las cuatro filas de
  texels del píxel de arriba, o todas menos una: cada fila se lee y se suma a lo ancho una sola vez y se queda en
  registros, que se turnan (sin copias, por macros). Mako pasa de 7 muestras por píxel a 3 texels con 1,5x.
- Lo que es igual entre cuatro texels (rango, contraste, cuánto afilar) se calcula una vez por celda. Lo que depende de la
  columna, una vez por tira.
- «Smooth edges» va en dos pases. El primero escala todo y deja un bit por texel con contraste (177 KB de 720 a 1080
  líneas, pedidos la primera vez que se enciende; si no hay memoria, se queda sin suavizar). El segundo reparte solo esos
  texels entre las 32 invocaciones, descarta pronto los que no son un escalón y vuelve a filtrar los píxeles que se
  mueven: uno o dos de cada cien. Antes todos los píxeles pagaban la búsqueda.
- «Skip flat areas» es ahora otra compilación: apagado no cuesta nada.

## Medido en PC (Quadro M3000M, Maxwell como la consola, 1280x720 a 1920x1080)

| | Tiempo frente al anterior | Instrucciones de la consola, con sus esperas |
| --- | --- | --- |
| Mako | 0,36 | 428 a 162 (0,38) |
| Mako y «Smooth edges» | 0,51 | 569 a unas 270 (0,47) |
| FSR 1 | 0,90 | 664 a 408 (0,61) |
| FSR 1 y «Smooth edges» | 0,84 | 878 a unas 580 (0,66) |

La segunda columna sale de contar el código que genera uam: el compilador de NVIDIA ya hacía bien el FSR 1 anterior y uam
no, por eso ahí se espera ganar más. En la consola se midieron 5,2 a 5,3 ms (Mako) y 8,5 a 8,9 (FSR 1); por esa regla
quedarían en unos 2 y unos 5,3. **Sin medir en la consola.**

## La imagen

- Mako: como mucho 1 paso de 255 de diferencia, en el 0,4 % de los píxeles.
- Frente a la imagen real de 1080 líneas, los mismos decibelios que antes en las cuatro formas (a 0,001).
- Empates: un píxel justo en el centro de un texel, a medio camino entre dos, o en una esquina donde el borde va igual de
  recto en las dos direcciones, antes caía a un lado u otro según el redondeo. Ahora hay una regla fija. Ahí la diferencia
  puede ser mayor: 3 de cada 10.000 píxeles con «Smooth edges», y en FSR 1 un puñado por imagen.
- Con recortes más grandes que la salida, «Smooth edges» mira ahora 4 texels siempre; antes, menos cuando no cabían.

## Cómo se comprobó

- `lsfg_mako_tests` compila los propios shaders como C++ (`tests/glsl.hpp`; `LsfgShaderExpand.cmake` con `CPLUSPLUS`) y
  los ejecuta en 16 tamaños: Mako contra su fórmula de 4 x 4, FSR 1 contra el texto de AMD, «Smooth edges» contra la regla
  escrita aparte, cada píxel escrito una vez y ninguno fuera, con basura alrededor del recorte. Las invocaciones de un
  grupo corren en orden distinto cada vez: así salió una carrera en el contador de movimientos. Seis fallos puestos a
  propósito, los seis detectados.
- El código de uam, en el intérprete: igual que la GPU del PC a 1 paso (Mako con bordes, 0 píxeles por encima; FSR 1 con
  bordes, 2).

# Menos ghosting en la forma ligera (`opt_agree`)

Encendida de fábrica. En el overlay: **Advanced** → **Image quality** → «Less ghosting», bajo «Light form», de la que depende.
**Medida en PC; en la consola, ni vista ni medida.** Cambia la imagen.

La doble imagen sale de mezclar dos reales que no coinciden a lo largo del movimiento: en el borde de algo que se mueve,
el campo es una mezcla de dos movimientos. Ahora son dos dibujos:

1. `shaders/lsfg/agree.frag`, pequeño (una celda por cada 16 píxeles del generador): prueba el movimiento del campo, el de ocho
   vecinos y ninguno, y se queda con aquel en que más se parecen los dos reales. Compara el brillo que la cadena ya calcula
   (imagen 4), del que se guarda también el del real anterior, por turnos en dos imágenes. Donde el campo ya acierta no busca.
2. `shaders/lsfg/light_agree.frag`: la mezcla de antes y, donde los dos reales no coinciden, también la del movimiento
   acordado. Pesa cada una por lo que coinciden sus dos texels; elegir una sola por píxel rompía las cosas finas.

Doce tramos de vídeos del usuario con el cuadro real de en medio como referencia. «Peor 5 %» es el error medio del 5 % de
píxeles que peor quedan, y «bordes», los bordes que el generado tiene de más (la doble imagen); en las dos, menos es mejor.
ms del dibujo en la GPU del PC:

| Tamaño y flujo | PSNR | SSIM | Peor 5 % | Bordes | Dibujo |
|---|---|---|---|---|---|
| 1280x720, 1/4 | 26,09 a 26,69 | 0,826 a 0,844 | 52,0 a 50,0 | 0,353 a 0,275 | 0,19 a 0,26 |
| 912x512, 1/4 | 24,96 a 25,59 | 0,801 a 0,823 | 54,9 a 52,4 | 0,260 a 0,196 | 0,10 a 0,15 |
| 1280x720, 1/2 | 26,76 a 27,07 | 0,846 a 0,854 | 50,3 a 49,1 | 0,335 a 0,270 | 0,26 |
| 1280x720, 1/1 | 27,13 a 27,20 | 0,853 a 0,857 | 48,9 a 48,3 | 0,335 a 0,271 | 0,28 |

No lo arregla todo: un poste que cruza muy deprisa y los números del marcador sobre un fondo en movimiento siguen mal en todas
las variantes probadas, porque en ninguno de los dos reales está lo que falta.

# Las esperas entre oleadas en el motor de cómputo (`opt_compute_wait`)

Encendida de fábrica. **Advanced** → **Optimizations** → «Compute-engine waits». La imagen es la misma. **Sin medir en la consola.**

`dkCmdBufBarrier` escribe la espera en el subcanal 3D. Cada oleada (26 en la forma ligera) pasaba así del motor de cómputo al
3D y de vuelta, y cada cambio de subcanal para la GPU. La clase de cómputo tiene los mismos métodos (`clb1c0.h` de NVIDIA:
`WAIT_FOR_IDLE` 0x0110 e `INVALIDATE_TEXTURE_DATA_CACHE_NO_WFI` 0x1288), así que `runtime/deko3d` los escribe ahí y la
cadena no sale del motor de cómputo hasta el dibujo.

# Con ventana compartida, NVN escribe en la entrada del generador

Antes NVN escalaba el cuadro del juego a una imagen y deko3d la copiaba a la historia del generador. Ahora la historia son dos
imágenes del puente y NVN escribe directamente en la que toca (`NvnBridge::input`, `FrameGen::set_history`): una copia menos por
cuadro, la misma imagen y la misma memoria. Con un solo cuadro en vuelo, nada lee la imagen que se está escribiendo.

En el simulador del PC, con las dos entradas modeladas, 48 partidas al azar (ventanas nuevas, recortes, pausas y ajustes) sin
errores; con las entradas cambiadas a propósito, miles.

# Antialiasing: FXAA y SMAA (`shaders/aa`)

Apagado de fábrica. En el overlay: **Advanced** → **Image quality** → «Antialiasing» (Off, FXAA, SMAA); en la app, el
primero de **Image**, con su ejemplo. En el perfil, `antialiasing = off | fxaa | smaa`, el mismo para dock y portátil.
**Medido en PC; en la consola, ni visto ni medido.** Cambia la imagen: para eso está.

## Qué hace

- Suaviza el cuadro terminado del juego, en su sitio, antes de nada: el cuadro real que se enseña, el escalador y el
  generador parten todos de él. También suaviza menús y letras, porque el plugin solo ve la imagen acabada.
- SMAA 1x con los ajustes HIGH del original. FXAA, con la fórmula de renut.
- Con él encendido no se usa «Smooth edges»: ya los ha suavizado.
- No necesita Frame Generation: funciona con él apagado (ver «Sin Frame Generation»). El escalador, desde el 2026-12-31,
  tampoco (ver «El escalador sin Frame Generation»).

## Dónde trabaja: en la textura del propio juego

Hasta el 2026-12-31 a las 18:52 hacía falta una copia entera del cuadro (8,3 MB a 1080 líneas), y sin ella salía
«(no memory)». Ahora se suaviza dentro de la textura en la que el juego ha dibujado (`WindowImages`, `layout_in_place`), con
Frame Generation o sin él. Sin él, lo que pide, además de las partes fijas de siempre (la cola de la GPU y su código):

| Alto del juego | SMAA | FXAA |
|---|---|---|
| 1080 | 1,6 MB | 3,6 MB |
| 900 | 1,3 MB | 2,6 MB |
| 720 | 1,0 MB | 1,8 MB |

- **Cómo la encuentra:** el gancho de `nvnMemoryPoolInitialize` anota dónde está la memoria de cada bloque de 1 MB o más, y
  deko3d la mapea por segunda vez, como ya se hacía con la del puente. Si no se puede mapear, no se intenta nada más con ella.
- **Cómo sabe que la lee bien:** NVN no dice cómo ordena una textura. Antes de tocarla, NVN y deko3d copian el mismo trozo de
  128x64 píxeles y se comparan. Hasta que coinciden, el cuadro sale sin suavizar; suele ser cosa de unos pocos. Si no
  coinciden con ninguna altura de bloque, se vuelve a la copia.
- **Texturas comprimidas:** con el antialiasing encendido al arrancar, las de la ventana se crean sin compresión. Si se
  enciende a mitad de partida en un juego que las tenía comprimidas, el overlay pide reiniciar.
- **Recortes:** si el juego dibuja en una parte de su textura, la última columna se repite 8 veces a la derecha, que es más de
  lo que lee ningún filtro.
- **Con la copia, como antes:** con el escalador y Frame Generation, en las ventanas de texturas propias del plugin y en los juegos cuya memoria
  no se puede mapear.

## Sin Frame Generation

Basta con que el perfil tenga uno de los dos encendido para que el plugin trabaje. Solo con el antialiasing no se leen los
shaders de LSFG ni se crea nada del generador.

- **La ventana es la del juego**, sin texturas nuevas. Solo si no se puede trabajar en ellas se hace una de dos
  (`Kind::pair` o `Kind::single`) con la copia: de 10 a 26 MB.
- **El juego no espera al suavizado** (`Ahead` en `presenter.cpp`). Al pedir su siguiente textura con el cuadro anterior aún
  en marcha, se le dice cuál toca, que la ventana las da por turno. La de verdad se coge cuando ese cuadro ya ha salido, como
  tarde con las siguientes órdenes del juego, así que nunca se tienen dos a la vez. Si la ventana diera otra, se pierde ese
  cuadro y no se vuelve a adelantar ninguna.
- **Al vuelo:** si el juego arrancó con alguno de los dos, el antialiasing se enciende y se apaga sin reiniciar. Si arrancó
  con los dos apagados, hay que reiniciarlo (`status_antialiasing_off_at_start`). Frame Generation, si el juego arrancó sin él,
  también desde el próximo inicio.

Simulador del PC (no es la consola), pantalla a 60 Hz y 1,8 ms de SMAA; fps y retraso hasta la pantalla:

| GPU / CPU, y cómo espera el juego | 3 texturas, sin plugin | 3, con SMAA | 2 texturas, sin plugin | 2, con SMAA |
|---|---|---|---|---|
| 12 / 8 ms, con la GPU | 60,0 · 42 ms | 60,0 · 32 ms | 60,0 · 13 ms | 60,0 · 15 ms |
| 14 / 4 ms, con la GPU | 60,0 · 46 ms | 60,0 · 31 ms | 60,0 · 15 ms | 57,0 · 17 ms |
| 9 / 12 ms, con la GPU | 60,0 · 38 ms | 60,0 · 33 ms | 55,4 · 11 ms | 60,0 · 16 ms |
| 12 / 8 ms, con la CPU | 60,0 · 25 ms | 60,0 · 32 ms | 57,4 · 9 ms | 56,0 · 15 ms |
| 14 / 4 ms, con la CPU | 60,0 · 29 ms | 60,0 · 31 ms | 57,6 · 13 ms | 50,6 · 21 ms |
| 9 / 12 ms, con la CPU | 60,0 · 21 ms | 60,0 · 33 ms | 31,9 · 19 ms | 44,5 · 22 ms |

Pierden fps los juegos de dos texturas que van al límite de la GPU.

## Por qué gasta poco

- SMAA va por bloques de 32x32 píxeles. El primer pase deja los bordes en bits, 32 píxeles en una palabra; el segundo mide
  cada borde contando bits en vez de leer texels uno a uno, y escribe en la misma imagen. Los pocos píxeles que lee otro
  bloque esperan en una lista para el tercero.
- FXAA lee la imagen una vez y calcula solo los píxeles que están en un escalón.
- El original de SMAA pide imágenes aparte: bordes, pesos y salida, 20,7 MB a 1080 líneas; el de FXAA, 8,3 MB. Aquí las
  marcas y la lista van en memoria que el cuadro aún no usa (la salida del hueco, o la imagen escalada y la entrada del
  generador): se añaden 88 KB. Solo si no caben ahí se pide un bloque propio (1,3 MB en SMAA y 3,3 en FXAA a 1080 líneas).
- Sin memoria para él se queda fuera y el overlay lo dice; nunca baja la altura del generador ni lo deja sin generar.
- La copia del cuadro (8,3 MB a 1080 líneas) solo se hace donde no se puede trabajar en la textura del juego.

## Medido en PC (Quadro M3000M, Maxwell como la consola; media de siete imágenes)

| | Original | Aquí | |
| --- | --- | --- | --- |
| SMAA, 1920x1080 | 0,85 ms | 0,40 ms | 0,47 |
| SMAA, 1280x720 | 0,42 ms | 0,21 ms | 0,51 |
| FXAA, 1920x1080 | 0,32 ms | 0,31 ms | 0,96 |
| FXAA, 1280x720 | 0,15 ms | 0,16 ms | 1,05 |

FXAA ya era de una pasada: aquí no se gana tiempo, se gana la imagen de 8,3 MB. Por lo que tarda esa GPU frente a la
consola a 768 MHz, saldrían unos 2 ms de SMAA y 1,5 de FXAA por cuadro real a 1080 líneas. **Sin medir en la consola.**

## La imagen, frente a los originales

Siete imágenes en cinco tamaños, en RGBA y en BGR. SMAA: de 3 a 29 píxeles con más de 1/255 de diferencia, sumadas las
siete, y de 141 a 214 en los 34 píxeles del marco. FXAA: de 34 a 146. En ruido puro la lista de SMAA se llena y lo que no
cabe se escribe en el momento.

## Cómo se comprobó

- Los propios shaders del proyecto contra los originales en la GPU del PC.
- El código final de uam, el de la consola, en el intérprete, en el sitio y con los bloques en orden al azar, contra la misma
  GPU: SMAA, 8 píxeles de 465.548 con más de 1/255; FXAA, de 8 a 38 por imagen (más si la lista se llena, como con ruido).
  Ninguna escritura fuera ni repetida.
- `lsfg_antialias_tests`: las marcas y la lista no se salen de la memoria dada ni se pisan, y ningún píxel queda sin grupo.
- El presentador entero en el simulador: con la opción apagada, 120 partidas al azar con las mismas llamadas a NVN que el
  plugin anterior. Encendida o cambiando en marcha, 360 más: va una sola vez por cuadro, antes que lo demás y con sitio.
  Nueve fallaron, y las nueve fallan igual con la opción apagada.
- En la textura del juego: un recorte dentro de una más ancha, contra la misma imagen a su tamaño, siete imágenes en seis
  tamaños en la GPU del PC. SMAA, nunca más de 1/255. FXAA, ni un píxel con anchos potencia de dos; con los demás, cerca de
  un 1 % de los suavizados, por el redondeo de 1/ancho en los empates. Nada escrito fuera.
- El presentador nuevo en el simulador, unas 190 partidas al azar: ventanas de dos y tres texturas, dos colas, otro hilo, la
  GPU colgada, memoria que no se puede mapear y texturas comprimidas. Con la opción apagada, las mismas llamadas a NVN que
  antes. Quedan los avisos de recorte que el plugin anterior da en las mismas partidas, alguno tras colgarse la GPU, y el
  cuadro que se pierde si la ventana no da las texturas por turno.

# El escalador sin Frame Generation (`framegen/within.cpp`)

Hasta el 2026-12-31 el escalador solo trabajaba con Frame Generation encendido. Ahora también solo, o con el antialiasing.
Sigue apagado de fábrica y se enciende en el mismo sitio («Upscaler» → «Mode»). Visto en la consola por el usuario: en Slime
Rancher, junto con el SMAA, unos 4 ms de GPU por cuadro.

## Cuándo hace algo, y cuándo no

- Solo cuando el juego dibuja en una parte de su ventana y deja que la consola estire ese recorte. Lo agranda hasta donde
  llegue la ventana, sin pasar de la pantalla: 1920x1080 en dock, 1280x720 en portátil.
- No hace nada si el juego estira él mismo su imagen, o si su ventana entera es más pequeña que la pantalla (la estira la
  consola después, fuera del alcance del plugin). El panel dice entonces «Nothing to upscale».
- Un recorte que no toque ni el borde de arriba ni el de abajo de la textura se deja como está.
- El juego tiene que arrancar con él encendido (o con el antialiasing o Frame Generation). Si no, el overlay pide reiniciar
  (`status_upscale_off_at_start`).

## Dónde trabaja: dentro de la textura del juego, sin copia

La imagen grande se escribe encima de la pequeña, en la misma textura (`WindowImages`, como el antialiasing). Una fila del
resultado sale de filas que están a su altura o más arriba, así que se va de abajo arriba, por tandas de filas que no pisan lo
que otra tanda aún tiene que leer (`within_plan.hpp`). Cerca de arriba, donde las dos imágenes casi coinciden, las filas de
origen se guardan antes en una franja aparte de 128. Con el recorte abajo, todo igual pero al revés.

| De → a | Tandas |
|---|---|
| 720 → 1080 | 7 |
| 900 → 1080 | 14 |
| 540 → 720 | 7 a 9 |
| 1008 → 1080 | 16 a 19 |

Memoria que pide de más: 1,3 MB a 1080 líneas, 1,1 a 900 y 0,9 a 720, menos que el SMAA. Con las partes fijas y el margen,
3,5 MB en total a 1080. Donde la textura no se puede mapear se trabaja sobre una copia: 11,3 MB en total a 1080.

Con el antialiasing, primero se suaviza y luego se agranda. Si no caben los dos, se queda el antialiasing.

## El ritmo

Es el del juego, y su cuadro siguiente no espera al escalador (`Ahead`, como en el antialiasing). La ventana recibe con cada
cuadro el recorte que le toca (`show_part`), porque el juego puede cambiarlo mientras el anterior aún se agranda.

Simulador del PC (no es la consola), 60 Hz, de 720 a 1080 líneas con 2 ms de escalador, el juego con tres texturas:

| GPU / CPU | Sin plugin | Con el escalador |
|---|---|---|
| 12 / 8 ms | 60,0 | 60,0 |
| 15,5 / 6 ms | 60,0 | 55,2 |
| 20 / 8 ms | 50,1 | 44,2 |
| 9 / 14 ms | 60,0 | 60,0 |

Lo que cuesta sale de la GPU del juego: si va al límite, pierde fps. Con dos texturas y la GPU al límite (15,5 ms) baja de 41
a 30, o de 60 a 30 si el juego la pide al final.

## Cómo se comprobó

- `lsfg_mako_tests`: los filtros de verdad, compilados para el PC, paso a paso sobre la misma imagen y estropeando antes todo
  lo que cada paso va a escribir. Mako, Mako con saltos de zonas lisas y «Smooth edges», y FSR 1, con el recorte arriba y
  abajo y de 90 a 1080 líneas: la misma imagen que el escalador de siempre.
- El presentador entero en el simulador. Con la opción apagada, las mismas llamadas a NVN que antes en 60 partidas al azar. Con
  ella encendida o cambiando en marcha, unas 220: cada cuadro se agranda una vez y sale con su recorte. Queda el cuadro que se
  pierde si la ventana no da las texturas por turno, igual que con el antialiasing.
- Los filtros con Frame Generation no cambian: la fila de inicio que ahora reciben es cero.

# Sin copiar antes el cuadro entero (`opt_few_copies`)

«Fewer copies», en la app y en «Optimizations» del overlay; encendida de fábrica. Lo que ya hacía la ventana compartida, ahora
en las ventanas propias del plugin, donde el juego dibuja por turno en dos o tres texturas suyas.

## Cuándo no hace nada

- Con el escalador elegido o con el antialiasing puesto: necesitan el cuadro entero en una imagen. Con el escalador elegido no
  actúa ni cuando el juego dibuja la ventana entera, porque Mako va y viene con el recorte y habría que rehacer el generador cada
  vez.
- En ventana compartida, que ya iba así, ni en la ventana del propio juego.
- Con el generador tan grande como la ventana, con «Scale generated frame once» apagada o si la ventana no es RGBA8.
- Si el juego no da más texturas que huecos tiene el puente: una textura no se puede volver a dibujar hasta que su par ha salido.

## Qué cambia por cuadro

| | Antes | Ahora |
|---|---|---|
| Captura del cuadro | copia entera | ninguna |
| Entrada del generador | deko3d la escala desde la captura | NVN la escala desde la textura del juego |
| Generado, el juego dibujando menos que su ventana | dibujo a ese tamaño y copia entera | dibujo al tamaño del generador y una copia que escala |
| Generado, la ventana entera | dibujo al tamaño del generador y una copia que escala | igual |
| Cuadro real | copia desde la captura | copia desde la textura del juego |

Con un hueco, NVN escribe directamente en la historia del generador. Con dos, en la imagen pequeña del hueco, libre hasta que se
dibuja allí el generado, y de ella se copia a la historia.

Las copias se graban por hueco y textura, cada vez que cambia el recorte, en dos mitades que se turnan: nunca se regraba una que
la GPU aún tenga pendiente.

## La imagen

- El cuadro del juego es idéntico byte a byte.
- El generado puede cambiar en algún píxel: lo escalan los filtros de NVN. Es lo mismo que hace «Scale generated frame once»
  desde el 2026-12-29, que ahora alcanza también a los juegos que dibujan menos que su ventana.

## Medido en PC (Quadro M3000M, Maxwell como la consola; mediana de 360 cuadros)

Lo que cuesta un cuadro aparte de la cadena: copias, escalado y el último dibujo de la forma ligera, con el generador a 512
líneas (360 en la ventana de 720).

| Ventana | El juego dibuja | Antes | Ahora | |
|---|---|---|---|---|
| 1080 | entera | 549 us | 424 us | -23 % |
| 1080 | 1600x900 | 576 us | 351 us | -39 % |
| 1080 | 900x506 | 242 us | 213 us | -12 % |
| 900 | entera | 436 us | 349 us | -20 % |
| 720 | entera | 289 us | 232 us | -20 % |
| 720 | 1000x562 | 244 us | 185 us | -24 % |

**Sin medir en la consola.** Allí las copias que se quitan no salen en el tiempo de generación del overlay, así que la mejora se
verá en la carga de la GPU y en los fps, no solo en esa cifra.

## Un juego con otra cola de la GPU

Lo que el juego dibuja en una textura espera a la copia del cuadro anterior porque van en la misma cola. Si manda comandos a otra,
la señal de «textura libre» se pone detrás de esa copia (`free_behind_copy`). Salió en el simulador.

## Cómo se comprobó

- El puente de verdad (`nvn_bridge.cpp`) con un NVN que ejecuta las copias sobre píxeles: 960 cuadros con ventanas, recortes,
  huecos y texturas al azar, con detector de errores de memoria. El cuadro real idéntico, nada escrito fuera de su sitio, y la
  memoria no pasa de la que se cuenta.
- El presentador entero en el simulador. Con la opción apagada y en ventana compartida, las mismas llamadas a NVN que
  antes en 30 partidas al azar. Con ella encendida o cambiando en marcha, 80: dos y tres texturas, uno y dos huecos, recortes en
  cada cuadro, otra cola, dos texturas pedidas a la vez, memoria justa. Cada cuadro sale entero y en su orden. Queda un caso: si
  la GPU se cuelga más de un cuarto de segundo, el cuadro generado de ese momento puede salir mal, como en ventana compartida.
