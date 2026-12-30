leaven_nx
=========

Copia el contenido de esta carpeta en la raíz de la microSD (Atmosphère).

  SaltySD/plugins/leaven_nx.elf                el plugin (se carga en todos los juegos)
  SaltySD/plugins/leaven_nx/profiles/<TID>/    perfiles por juego
  switch/.overlays/leaven_nx.ovl               el overlay (Ultrahand / Tesla); no
                                               incluye FPSLocker y puede convivir con él
  switch/leaven_nx/prepare.nro                 prepara la caché de shaders
  atmosphere/contents/0000000000534C56/        SaltyNX sin bloqueo de 120 Hz (si viene incluido)

Si tenías la versión anterior, que se llamaba «lsfg switch», antes de copiar:
borra SaltySD/plugins/lsfg-switch.elf y switch/.overlays/lsfg switch.ovl (con
los dos plugins a la vez, los juegos cargarían ambos) y cambia el nombre de las
carpetas SaltySD/plugins/lsfg-switch y switch/lsfg-switch a leaven_nx.

Este paquete NO contiene Lossless.dll ni su caché de shaders. Copia tu propia
copia legal de Lossless Scaling a:

  /switch/leaven_nx/Lossless.dll

y abre prepare.nro una vez desde el menú de homebrew. La caché queda en
/switch/leaven_nx/cache.

Licencia: GPL-3.0-or-later (ver LICENSE.txt y THIRD_PARTY_NOTICES.md).
