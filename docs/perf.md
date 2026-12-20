# Rendimiento

**Ninguna cifra de este archivo está medida en lsfg switch.** No había consola en el entorno donde se escribió el
código. Las columnas «renut» son las que publica renut (en su port, no dentro de un juego NVN); las de lsfg switch
están vacías hasta medirlas con el método de abajo.

## Método

1. Activa el juego con un modo fijo (x2 @30 dock, generador a 720p, Performance, flow 1/4).
2. En el overlay, *Optimisations*: todas activadas. Anota `Gen` (media y máximo, en ms de GPU entre los timestamps
   de la cadena) tras 30 s.
3. Desactiva **una** optimización, espera 30 s y anota. Vuelve a activarla. Repite para cada una.
4. Con *A/B check* a 5 s, deja correr un minuto con cada optimización activada: el estado debe decir
   `A/B n/n same`. Una sola diferencia descarta la optimización (se deja desactivada por defecto).
5. Las microoptimizaciones 643-648 se activan por defecto solo si mejoran y pasan el A/B.

## Resultados

| Optimización | A/B | renut | lsfg switch: ms de GPU sin → con | A/B byte a byte |
|---|---|---|---|---|
| Ondas (`waves`) | 640 | 84 → 41 barreras | — | igualdad de orden verificada en PC; en GPU sin medir |
| Escritura directa | 641 | — | inherente (puente NVN) | — |
| Real desde historial | 642 | — | inherente | — |
| Escalar en el present | 649 | — | inherente | — |
| Dibujar en historial | 650 | una copia a pantalla completa menos | — | — |
| Dibujar en slot | 652 | una copia menos en la cola del juego | inherente | — |
| Copias con blit 2D | 653 | 0,40 frente a 0,57 ms a 1280×720 | — | — |
| Baja latencia | — | hasta un intervalo de latencia | — | no aplica |
| 643 skip L2 flush | 643 | sin mejora | — | — |
| 644 one closing barrier | 644 | sin mejora | — | — |
| 645 one flush | 645 | sin mejora | inherente | — |
| 646 present light barrier | 646 | sin mejora | — | — |
| 647 sampler base level | 647 | sin mejora | — | — |
| 648 skip unshown | 648 | sin mejora | — | — |
| Mako rápido (720p → 1080p) | — | — | — | test aritmético en PC |
| Mako FP16 | — | — | — | — |

## Coste fijo del diseño

El puente NVN añade por frame real una copia de la textura de ventana a una imagen lineal (2D engine) y, por frame
generado, una copia de vuelta. En juegos con ventana virtual (dos texturas) se suma una copia de la textura del juego
a la de ventana. Estas copias también están sin medir.
