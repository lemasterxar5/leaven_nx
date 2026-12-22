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

## Aplicadas (20)

| # | Cambio | Ahorro a 720p |
|---|---|---|
| 1 | Scratch de la cola de deko3d de 64 KiB a 4 KiB por warp: los 200 shaders de LSFG preparados y los del plugin piden 2 KiB como mucho | 7,5 MB |
| 2 | Cada shader del plugin se comprueba contra ese scratch al cargar (falla en vez de corromper) | seguridad de 1 |
| 3 | El límite de scratch del generador es el de la cola | seguridad de 1 |
| 4 | Salidas del puente de 4 a 2 (x2: una generada y la real de Mako); x3/x4 nunca se usan | 7,5 MB |
| 5 | Una construcción con más frames generados que salidas se rechaza | seguridad de 4 |
| 6 | La imagen de Mako solo existe mientras Mako está activo | 4,2 MB sin Mako |
| 7 | La imagen de Mako se suelta al desactivarlo | 4,2 MB |
| 8 | Cambiar Mako no reconstruye el generador | sin pico doble |
| 9 | La imagen de Mako solo se crea si cabe (deko3d aborta si no) | seguridad |
| 10 | Un frame sin imagen de Mako se presenta tal cual, sin leer memoria nula | seguridad |
| 11 | Las imágenes de la comprobación se sueltan en cada construcción | hasta 18 MB |
| 12 | Las imágenes de la comprobación solo se crean si caben | seguridad |
| 13 | Las copias de los shaders leídas de la caché se sueltan tras subirlas a la GPU | ~0,4 MB |
| 14 | Lo que la caché no usa de sus 4 MiB reservados pasa al pool | ~2 MB |
| 15 | Margen tras construir de 4 a 1 MiB (los trozos de control de deko3d son de 1 KiB y se reutilizan) | 3 MB de reserva |
| 16 | Estimación previa realista: pedía 60 MB a 720p para lo que ocupa ~40 | 20 MB de reserva |
| 17 | La estimación no cuenta lo ya construido (una reconstrucción no se rechaza en falso) | — |
| 18 | El pool crece del juego de 2 en 2 MiB, no de 8 en 8 (otros juegos pierden hasta 6 MB menos) | hasta 6 MB |
| 19 | El volcado da la memoria libre del pool en cada momento | diagnóstico |
| 20 | Perfil de Sparking Zero: generador de nuevo a 720p y reserva de 84 a 62 MB | 22 MB al juego |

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
| 27 | Trozos de comandos de 4 a 2 (−0,5 MB) | menos frames en vuelo, posibles esperas |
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
