lsfg switch
===========

Copia el contenido de esta carpeta en la raíz de la microSD (Atmosphère).

  SaltySD/plugins/lsfg-switch.elf              el plugin (se carga en todos los juegos)
  SaltySD/plugins/lsfg-switch/profiles/<TID>/  perfiles por juego
  switch/.overlays/lsfg switch.ovl             el overlay (Ultrahand / Tesla); no
                                               incluye FPSLocker y puede convivir con él
  switch/lsfg-switch/prepare.nro               prepara la caché de shaders
  atmosphere/contents/0000000000534C56/        SaltyNX sin bloqueo de 120 Hz (si viene incluido)

Este paquete NO contiene Lossless.dll ni su caché de shaders. Copia tu propia
copia legal de Lossless Scaling a:

  /switch/lsfg-switch/Lossless.dll

y abre prepare.nro una vez desde el menú de homebrew. La caché queda en
/switch/lsfg-switch/cache.

Licencia: GPL-3.0-or-later (ver LICENSE.txt y THIRD_PARTY_NOTICES.md).
