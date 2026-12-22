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
