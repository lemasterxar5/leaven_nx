# Lo que el plugin añade al arranque de un juego

SaltyNX carga los plugins y ejecuta su `main` antes de que el juego empiece: el juego espera. Ahí el plugin lee los shaders, porque
con el juego en marcha puede no quedarle ninguna sesión con la tarjeta.

## De dónde salía el tiempo

Medido en el `saltynx.log` de la consola (unos 43 arranques con generación y 3 sin ella, hasta la 0.1.5):

| | Con generación | Sin ella |
|---|---|---|
| Hasta que el juego empieza, en total | 12-15 s | 5-8 s |
| El plugin antes de los shaders | 2-3 s | |
| Los 208 archivos de shaders, uno a uno | 7-9 s | |
| Después | 3-4 s | |

Cada `SaltySDCore_*` de archivos es una llamada al servicio de SaltyNX, y con su registro encendido (`/SaltySD/flags/log.flag`, que iba en
nuestro paquete) el servicio abre, escribe y cierra `saltynx.log` en cada una: unos 6,5 ms. Un `SaltySDCore_printf` son cinco.

## Qué se ha cambiado

- **Un solo archivo de shaders**, `/switch/leaven_nx/cache/start.pack` (`common/cache-pack`): una copia de todas las cachés preparadas, sin los
  módulos repetidos. Se comprueba entero (CRC32) y contra las carpetas de las que salió. Si falta, está dañado o es viejo, el plugin lee las
  carpetas como antes y lo escribe de nuevo. La app lo hace al abrirse y al preparar los shaders.
- **Las líneas del plugin** se juntan y salen en tres escrituras (`start_log`). Con el registro apagado no se pide nada.
- **Los nombres que SaltyNX buscaba** (`__syscall_*`, dos líneas de registro cada uno) quedan nulos al enlazar (`no_syscalls.s`). Con
  `--defsym=...=0` no sirve: en un plugin ese cero se recoloca y newlib saltaría a él. `CheckPluginElf.cmake` lo vigila.
- La memoria compartida de SaltyNX se pide y se mapea una vez, no dos.
- El estudio de las importaciones y los archivos de desarrollo (`trace.flag`, `coexist.flag`, `imports.txt`) solo con `report.flag`.
- **El registro de SaltyNX ya no va encendido en el paquete.** La app lo enciende y lo apaga (Help > Report a problem) y avisa en la portada si
  está encendido.

## Llamadas a la tarjeta

Contadas ejecutando el `leaven_nx.elf` de verdad en un emulador de ARM, con SaltyNX fingido y 8 configuraciones (208 archivos):

| | 0.1.5 | Ahora, registro encendido | Ahora, apagado |
|---|---|---|---|
| Con generación | 1418 | 134 | 53 |
| Con generación, el primer arranque sin el archivo único | | 990 | 909 |
| Con todo apagado en el juego | 331 | 109 | 28 |

La 0.1.5 con el registro apagado: 1161 y 79. De la tarjeta se leen 0,6 MB en vez de 2,3. El plugin ocupa 987.224 bytes cargado, 43 KB menos.

## Medido en la consola

De su `saltynx_core.log`, 2027-01-01, lo que el juego espera al plugin:

| | Espera |
|---|---|
| Antes, 208 archivos uno a uno | 6.725 ms |
| Con `start.pack` | 592 y 430 ms |
| Con `start.pack`, sin leer shaders | 370 ms |
| Con la 0.1.6 en Slime Rancher, de su volcado (línea `start:`) | 243 ms |

Son cuatro arranques con el registro encendido. Apagado no está medido.

## Qué queda fuera

- Lo que tarda el propio SaltyNX (cargar el plugin, NX-FPS, ReverseNX-RT) no cambia: con su registro encendido es ya la mayor parte.
- `fread` en SaltyNX va de 1 KB en 1 KB por el búfer de newlib. Se arreglaría dentro de SaltyNX, no aquí.
- Con el registro apagado no hay `leaven_nx.log` ni `saltynx_core.log`. El tiempo del arranque sale en el volcado del overlay, en la línea
  `start:`.
