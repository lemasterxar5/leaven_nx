# Optimizaciones de memoria (idénticas píxel a píxel)

Contexto: Dragon Ball Sparking! Zero no deja memoria libre al plugin, así que
todo sale de lo que SaltyNX aparta antes de arrancar el juego (`reserve_mb`), y
lo que se aparta le falta al juego: con 88 MB su decodificador de vídeo se
quedaba sin memoria. Con el generador a 540p y 84 MB la generación funcionó y
dejó 14,6 MB libres: el plugin usaba unos 69 MB.

Medido en el PC con el grafo real (1280x720, flujo 1/4): las imágenes de LSFG
son 12 MB (10,8 de historia y generada, 1,3 intermedias). El resto era del
puente NVN/deko3d, la cola de deko3d y reservas que no se usaban.

Criterio: ningún cambio altera un solo píxel de lo que se presenta. Lo que
cambia la imagen (resolución, formato, flujo, fp16) queda fuera.

## Aplicadas: 20 optimizaciones

Memoria:

| # | Optimización | Ahorro a 720p |
|---|---|---|
| 1 | Scratch de la cola de deko3d de 64 a 4 KiB por warp (los 200 shaders de LSFG y los del plugin piden 2 KiB como mucho) | 7,5 MB |
| 2 | Sin las salidas del puente para x3/x4 (4 a 2) | 7,5 MB |
| 3 | La salida del frame real solo con Mako; sin él, el real vuelve desde la captura | 3,7 MB sin Mako |
| 4 | Mako escribe directamente en la entrada del generador cuando tienen el mismo tamaño (era una copia exacta) | 4,2 MB con Mako |
| 5 | La imagen propia de Mako solo existe si Mako no puede escribir en la entrada | 4,2 MB |
| 6 | Esa imagen se suelta al desactivar Mako | 4,2 MB |
| 7 | Precarga sin duplicados: 51 ficheros distintos de 200 (510 KiB de 1,9 MiB) | 1,4 MB |
| 8 | Lo que la caché no usa de sus 4 MiB pasa al pool | ~2 MB |
| 9 | Copias de los shaders liberadas tras subirlos a la GPU | ~0,4 MB |
| 10 | Trozos de comandos de deko3d de 4 a 2 (solo hay un frame en vuelo) | 0,5 MB |
| 11 | Margen tras construir de 4 a 1 MiB | 3 MB de reserva |
| 12 | Estimación previa realista (pedía 60 MB a 720p para ~37) | 23 MB de reserva |
| 13 | La estimación no cuenta lo ya construido | — |
| 14 | El pool crece del juego de 2 en 2 MiB, no de 8 en 8 | hasta 6 MB en otros juegos |
| 15 | Perfil de Sparking Zero: generador a 720p y reserva de 84 a 54 MB | 30 MB al juego |

Tiempo de GPU:

| # | Optimización | Ahorro |
|---|---|---|
| 16 | Con Mako, sin el dibujo a pantalla completa de su imagen a la entrada del generador | un pase de 1280x720 por frame |
| 17 | Con Mako, una sola barrera completa (drenado de la GPU) donde había dos seguidas | una espera de GPU por frame |
| 18 | Las tres copias del puente (captura, restauración, salida) cubren el recorte del juego y un margen de 16 píxeles, no la textura entera | proporcional a la resolución dinámica |

Tiempo de CPU y memoria de control:

| # | Optimización | Ahorro |
|---|---|---|
| 19 | Sin binds repetidos entre dispatches de LSFG (shader, texturas, imágenes, uniformes) | menos comandos de control (16 B cada uno) y menos trabajo al enviar |
| 20 | El caché se elige por la cabecera antes de leer sus 25 módulos; el muestreo de diagnóstico pasa de cada 4 a cada 30 frames | construcciones más rápidas; ~800 lecturas sin caché menos en el hilo del juego |

## Cuándo se toma la memoria (`reserve_when`)

De fábrica, `reserve_mb` se aparta antes de arrancar el juego (`start`). Con
`reserve_when = running` no se aparta nada antes, salvo 2 MiB para las cachés
de shaders (4 en `start`), y el plugin toma lo que necesita, hasta
`reserve_mb`, cuando el juego crea su ventana: pide direcciones al SDK
(`nn::os::AllocateAddressRegion`) y páginas al núcleo, que salen del cupo del
propio juego. Siempre le deja 16 MiB sin mapear.

Es para juegos que reparten toda su memoria al arrancar. Tears of the Kingdom
da a su montón todo lo que hay libre menos 1080 MiB, que va mapeando mientras
se juega: lo apartado antes sale de ese montón, y sin ello no termina de
arrancar; lo tomado después sale de los 1080. Solo existe en juegos cuyo
`main.npdm` declara recurso de sistema; en los demás el plugin sigue como sin
`reserve_mb`. El volcado dice cuánto tomó y lo mínimo que le ha quedado al
juego («heap taken while the game runs»).

En el overlay es **Take it from the running game**, apagado de fábrica, debajo
de **Set aside for this game**: en la página del juego y, con él cerrado, en
«Memory set aside per game». Se guarda en el perfil y vale desde el siguiente
arranque. Encendido, la cantidad de encima es lo máximo que puede tomar («up to
40 MB, 28 taken»); si no había ninguna, pone la que pide el plugin o 64 MB. Al
apagarlo vuelve lo que estuviera apartado antes de encenderlo, o nada: nunca
deja esa misma cantidad apartada antes de arrancar, que es lo que cierra a
Tears. Donde no se puede, el plugin lo avisa al arrancar y pone «Not in this
game».

## Pedir el resto al juego (`ask_game`)

Cuando un perfil aparta memoria (`reserve_mb`) y el juego trae su propio
`aligned_alloc`, el plugin no le pide nada más: el de Pokémon Espada cierra el
juego cuando no tiene qué dar. Todo tiene que caber entonces en lo apartado.

Super Mario Odyssey no puede con eso: pide una cantidad fija al arrancar y
con 26 MB apartados se cierra (con 12 arranca), y el generador necesita 27 en
una ventana compartida a 720 líneas. Su asignador, en cambio, dio 19 MiB y al
no poder dar más dijo que no sin cerrarse.

Con `ask_game = true` en `[presentation]`, lo que falta se le pide al juego en
cuanto crea su ventana, en una pieza, dejándole siempre 16 MiB. Apagado de
fábrica: sin él todo sigue igual. Un asignador que se vio que cierra el juego
no se toca ni con la opción. El volcado dice además cuánta memoria le queda al
proceso («left to map»), que es lo que aún se podría apartar.

## La barra de memoria del overlay (`memory_mb`)

**Memory bar** en la página del juego: cuántos MB puede tener el plugin en
total, de 16 a 128, movible con el juego en marcha. En **Auto** (de fábrica,
`memory_mb = 0`) todo sigue igual que sin ella.

Con un número puesto:

- El generador se hace de las líneas que quepan, hasta las pedidas en
  **Generator height**: 1080, 900, 810, 720, 648, 600, 540, 512, 480,
  432 y 360, con cualquier flujo. Menos líneas es menos detalle en el
  cuadro generado; el cuadro real no cambia.
- Se le pide al juego lo que falte y se le dejan 4 MiB libres, no 16. Es lo
  que permite que quepa, y también lo que puede cerrar un juego que luego
  necesite más.
- Al bajarla, lo que ya no hace falta vuelve al juego en el momento.
- Con `window_textures = auto`, si no cabe una ventana propia se usa la
  compartida con las texturas del juego. Eso solo se decide cuando el juego
  crea su ventana: por eso la primera vez hay que guardar el perfil y
  reiniciar. Debajo de la barra se dice cuánto hace falta en cada caso.

No devuelve en marcha la memoria tomada con `reserve_when = running`, ni
agranda el montículo del proceso (`svcSetHeapSize`): solo reparte lo que el
juego tiene libre.

Cuando el generador empieza, o vuelve a empezar con otras líneas por la barra,
sale un aviso en pantalla («Generating: 648 lines, 28 MB»). Lo pone el overlay,
así que solo sale mientras leaven_nx está cargado, a la vista u oculto.

## Protecciones (aparte, no cuentan como optimización)

Si algo no cabe, la generación se desactiva con un mensaje en vez de que deko3d
aborte el juego: margen tras construir, imagen de Mako y de comprobación solo
si caben, scratch de cada shader comprobado, x2 comprobado, frame sin imagen de
Mako presentado tal cual, memoria libre en el volcado.

## Descartadas (40)

Idénticas pero no viables ahora, o no idénticas:

| # | Idea | Por qué no |
|---|---|---|
| 21 | 4 texturas de ventana en vez de 5 (−3,7 MB) | mismos píxeles, pero puede cambiar el ritmo de frames |
| 22 | El generador escribe directamente en la salida del puente (−3,7 MB) | las escrituras en salidas pitch-linear no se veían (direct_out desactivado bajo el puente) |
| 23 | La historia son las capturas (−7,4 MB) | incorrecto con resolución dinámica (recorte cambiante) |
| 24 | Solapar imágenes intermedias de vida corta (−~1 MB) | el orden por olas mueve los pases; riesgo de leer datos pisados |
| 25 | Las salidas del puente como texturas de la ventana (sin copia) | distinta disposición (lineal frente a bloques) |
| 26 | Leer la textura del juego sin capturarla (−7,4 MB) | mapear el pool del juego en deko3d; sin probar |
| 27 | Trozos de comandos de 256 a 64 KiB (−0,4 MB) | tamaño de un frame sin medir; desbordar aborta deko3d |
| 28 | Trozos de comandos de 256 a 128 KiB (−0,5 MB) | sin medir; desbordar aborta deko3d |
| 29 | Alineación de texturas del puente según NVN en vez de 64 KiB (−0,2 MB) | poco ahorro |
| 30 | Reutilizar el hueco de alineación en el pool (−0,15 MB) | riesgo en el asignador central |
| 31 | Devolver al juego trozos del pool vacíos | solo en hilos del SDK; no aplica a este juego |
| 32 | Reserva exacta de la caché con una pasada previa | lo cubre la 14 |
| 33 | Reducir .bss/.data del plugin (690 KB) | la alineación de 2 MB de SaltyNX lo absorbe |
| 34 | Pila del worker más pequeña | ídem |
| 35 | Pila del registro en anillo | ídem |
| 36 | Descriptores exactos | KB |
| 37 | Marcas de tiempo solo al perfilar | 8 KB |
| 38 | Quitar ZeroFillInit | no ahorra memoria |
| 39 | Soltar el generador con la generación apagada | el pool de este juego no vuelve al juego |
| 40 | Formatos rgba16f a rgba8 | cambia píxeles |
| 41 | Bajar la resolución del generador | cambia píxeles (calidad) |
| 42 | Cambiar la escala del flujo | cambia píxeles |
| 43 | Mako en fp16 | cambia píxeles |
| 44 | Comprimir la historia | cambia píxeles |
| 45 | Una sola captura | detiene al juego hasta que la GPU termine |
| 46 | Compartir la imagen de Mako con la entrada del generador | sus vidas se solapan |
| 47 | Usar las 2 texturas del juego entre las 5 de la ventana | la ventana virtual tiene que ser dueña de las suyas |
| 48 | Compartir salidas entre frames generados | x2 solo tiene una |
| 49 | Mako escribe en la salida real y el generador lee de ella (−4,2 MB) | escritura de cómputo en pitch-linear (mismo problema que 22) |
| 50 | Crear la GPU solo al activar | ya es así |
| 51 | Banderas de caché del pool de la ventana | no ahorra |
| 52 | Soltar la caché precargada tras construir (−2 MB) | las reconstrucciones la necesitan y la SD no es accesible |
| 53 | Precargar solo la red que se usa (−1,7 MB) | el overlay puede cambiar de red/flujo en partida |
| 54 | Leer la caché sin copiarla | lo cubre en parte la 13 |
| 55 | Alineación del bloque de código | bytes |
| 56 | shrink_to_fit de los vectores del grafo | KB |
| 57 | Quitar Usage2DEngine de la historia | puede cambiar la disposición; sin probar |
| 58 | Uniformes y descriptores en un bloque | KB |
| 59 | Memoria de comandos de la ventana virtual | 16 KB |
| 60 | Granularidad del pool de 16 a 8 bytes | KB |

## Segunda tanda (2026-12-31)

La imagen no cambia. Calculado con los tamaños que usan deko3d y el puente; **sin medir en la consola**.

| Qué | Ahorra |
|---|---|
| Scratch por warp de 4 a 2 KiB, lo que piden todos los shaders | 256 KiB |
| Memoria de comandos de la cola de 512 a 256 KiB (un cuadro escribe 38, 88 con la cadena entera) | 256 KiB |
| Porciones de comandos de 256 a 64 KiB, dos (un cuadro usa menos de 8) | 384 KiB |
| Código solo de los pases que se ejecutan | ~70 KiB |
| Historia del generador en bloques de 4 u 8 GOBs donde los de 16 dejan filas vacías (`block_linear::tightest_gobs`): 540 líneas ocupaban 640 y ahora 544 | 720 KiB a 540 líneas, 960 a 1080; nada a 512 ni a 640. No con ventana compartida, donde la dispone NVN |

`opt_agree` gasta parte: la segunda imagen de brillo y la del movimiento acordado.

El plugin cuenta además lo que va a gastar con más exactitud: antes suponía de más y elegía una altura menor de la que cabía.
Generador y puente, en KiB, con ventana de 1080 líneas y flujo 1/4:

| Altura | Ventana compartida | Ventana propia |
|---|---|---|
| 720 | 13.312 | 12.920 |
| 648 | 12.132 | 11.196 |
| **640** (nueva) | 10.284 | 10.212 |
| 600 | 9.804 | 9.468 |
| 540 | 8.752 | 7.960 |
| 512 | 6.624 | 6.552 |

640 líneas entra en la lista que se prueba, de mayor a menor, cuando la altura pedida no cabe (nunca sube de la pedida): son bloques enteros de NVN y cuesta 1,8 MB menos que 648. En Breath
of the Wild quedan unos 11.377 KiB para el generador y el puente, según el volcado del 2026-12-31: caben 640 líneas donde ahora
usa 540, un 40 % más de píxeles.

## Sin imágenes del tamaño de la ventana (`opt_few_copies`, 2027-01-01)

En las ventanas propias, el puente ya no guarda el cuadro entero del juego. Calculado, **sin medir en la consola**:

| Ventana | Generador | Menos por hueco, el juego la dibuja entera | Menos por hueco, dibuja menos |
|---|---|---|---|
| 1080 | 910x512 | 7,8 MB | 14,0 MB |
| 900 | 910x512 | 5,4 MB | 9,1 MB |
| 720 | 640x360 | 3,5 MB | 6,1 MB |

Ya descontado lo que ocupan de más las copias grabadas por textura (0,1 MB por hueco). Lo que se ahorra no se gasta en un segundo
hueco (`spared_bytes`). Cuándo no actúa: `docs/optimizaciones-gpu.md`.
