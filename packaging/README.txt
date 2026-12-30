leaven_nx
=========

Copy the contents of this folder to the root of the microSD card (Atmosphere).

  SaltySD/plugins/leaven_nx.elf                the plugin (loads in every game)
  SaltySD/plugins/leaven_nx/profiles/<TID>/    per-game profiles
  switch/.overlays/leaven_nx.ovl               the overlay (Ultrahand / Tesla); it
                                               does not include FPSLocker and can
                                               live next to it
  switch/leaven_nx/prepare.nro                 prepares the shader cache
  atmosphere/contents/0000000000534C56/        SaltyNX without the 120 Hz limit (if included)

If you had the version called "lsfg switch", before copying: delete
SaltySD/plugins/lsfg-switch.elf and switch/.overlays/lsfg switch.ovl (with both
plugins, games would load the two) and rename the folders
SaltySD/plugins/lsfg-switch and switch/lsfg-switch to leaven_nx.

This package contains NEITHER Lossless.dll nor its shader cache. Copy your own
legal copy of Lossless Scaling to:

  /switch/leaven_nx/Lossless.dll

and open prepare.nro once from the homebrew menu. The cache is kept in
/switch/leaven_nx/cache.

License: GPL-3.0-or-later (see LICENSE.txt and THIRD_PARTY_NOTICES.md).
