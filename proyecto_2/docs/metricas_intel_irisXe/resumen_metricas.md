# Resumen de Métricas de Benchmarking — Sobel RGBA32 (Intel AVX2 + Intel Iris Xe)

* **Fuente de datos:** `bench_intel_iris_xe_summary.csv` y `bench_intel_iris_xe_raw.csv`
* **Protocolo:** `warmup = 3`, `iters = 30` por resolución y variante
* **Paralelismo nominal (`P`):** `Seq = 1`, `SIMD AVX2 = 8` carriles por vector de 256 bits, `GPU Intel Iris Xe = 80` Execution Units (EUs)
* **Validación de exactitud:** `exact_match = 1` (`max |O_seq - O_par| == 0`, `MAE == 0.0`) en el 100% de las corridas.

## 1. Tabla Comparativa Completa

| Resolución | Variante | P | Med Total (ms) | Std Total (ms) | Med Kernel (ms) | Std Kernel (ms) | H2D (ms) | D2H (ms) | Speedup Total | Speedup Kernel | Q Total (MP/s) | Q Kernel (MP/s) | Eficiencia Total | Eficiencia Kernel |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 512x512 | `seq` | 1 | 1.599 | 0.089 | 1.599 | 0.089 | 0.000 | 0.000 | 1.00x | 1.00x | 163.9 | 163.9 | 100.00% | 100.00% |
| 512x512 | `simd` | 8 | 0.235 | 0.018 | 0.235 | 0.018 | 0.000 | 0.000 | 6.81x | 6.81x | 1116.9 | 1116.9 | 85.17% | 85.17% |
| 512x512 | `gpu_naive` | 80 | 0.593 | 0.128 | 0.087 | 0.042 | 0.015 | 0.011 | 2.70x | 18.38x | 442.4 | 3013.9 | 3.37% | 22.98% |
| 512x512 | `gpu_tiled` | 80 | 0.415 | 0.093 | 0.054 | 0.002 | 0.015 | 0.012 | 3.86x | 29.35x | 632.4 | 4811.9 | 4.82% | 36.69% |
| 1920x1080 | `seq` | 1 | 12.537 | 0.179 | 12.537 | 0.179 | 0.000 | 0.000 | 1.00x | 1.00x | 165.4 | 165.4 | 100.00% | 100.00% |
| 1920x1080 | `simd` | 8 | 1.751 | 0.147 | 1.751 | 0.147 | 0.000 | 0.000 | 7.16x | 7.16x | 1184.0 | 1184.0 | 89.48% | 89.48% |
| 1920x1080 | `gpu_naive` | 80 | 3.615 | 0.368 | 0.664 | 0.039 | 0.523 | 0.534 | 3.47x | 18.87x | 573.5 | 3121.3 | 4.33% | 23.59% |
| 1920x1080 | `gpu_tiled` | 80 | 3.220 | 0.288 | 0.537 | 0.038 | 0.514 | 0.629 | 3.89x | 23.36x | 644.1 | 3862.9 | 4.87% | 29.19% |
| 3840x2160 | `seq` | 1 | 52.202 | 1.875 | 52.202 | 1.875 | 0.000 | 0.000 | 1.00x | 1.00x | 158.9 | 158.9 | 100.00% | 100.00% |
| 3840x2160 | `simd` | 8 | 7.624 | 0.101 | 7.624 | 0.101 | 0.000 | 0.000 | 6.85x | 6.85x | 1087.9 | 1087.9 | 85.59% | 85.59% |
| 3840x2160 | `gpu_naive` | 80 | 10.814 | 0.565 | 2.943 | 0.068 | 2.419 | 2.327 | 4.83x | 17.74x | 767.0 | 2818.1 | 6.03% | 22.17% |
| 3840x2160 | `gpu_tiled` | 80 | 10.418 | 0.290 | 2.697 | 0.094 | 2.382 | 2.343 | 5.01x | 19.36x | 796.2 | 3075.4 | 6.26% | 24.19% |

## 2. Contraste GPU Naive (`uchar4`) vs. GPU Tiled (`18x18` en SLM)

| Resolución | Kernel Naive (ms) | Kernel Tiled (ms) | Mejora Tiled vs Naive (Kernel) | Total Naive (ms) | Total Tiled (ms) | Fracción H2D+D2H en Total (Tiled) |
|---|---:|---:|---:|---:|---:|---:|
| 512x512 | 0.087 | 0.054 | **-37.4% (1.60x)** | 0.593 | 0.415 | 6.5% |
| 1920x1080 | 0.664 | 0.537 | **-19.2% (1.24x)** | 3.615 | 3.220 | 35.5% |
| 3840x2160 | 2.943 | 2.697 | **-8.4% (1.09x)** | 10.814 | 10.418 | 45.4% |

## 3. Observaciones Arquitectónicas Clave

1. **Dominio de cómputo en GPU (`T_kernel`):** La GPU Intel Iris Xe (80 EUs) alcanza hasta **4.81 GPix/s** (`29.4x` en `512x512`) y **3.08 GPix/s** (`19.4x` en `4K`) con el kernel `sobel_rgba_tiled`, superando a CPU SIMD AVX2 (`~1.09–1.18 GPix/s`, `~6.8–7.2x`) por un factor de `2.8x` a `4.3x` en cómputo puro.
2. **Impacto de memoria local SLM (`18x18`):** Cargar cooperativamente mosaicos `18x18` en SLM reduce el tiempo de kernel respecto a `gpu_naive` en todas las resoluciones (**37.4%** menos tiempo en `512x512`, **19.2%** en `1080p` y **8.4%** en `4K`), amortiguando las lecturas redundantes de vecindad `3x3`.
3. **Cuello de botella de transferencias y WDDM (`T_total`):** Al tratarse de un stencil `3x3` de baja intensidad aritmética (*memory-bound*), las copias `H2D + D2H` (33.2 MB ida y vuelta en 4K) más la sincronización del driver Windows WDDM representan la mayor parte de `T_total`, permitiendo que **CPU SIMD AVX2** (sin copias explícitas, eficiencia paralela `85–89%`) gane en tiempo extremo a extremo para un solo frame aislado.
4. **Gráficas generadas (en `graficas/`):**
   * `01_tiempos_comparativa.png` — Tiempos medianos (escala logarítmica) con barras de desviación estándar.
   * `02_speedup_comparativa.png` — Contraste `S_kernel` vs. `S_total`.
   * `03_desglose_gpu_naive_vs_tiled.png` — Desglose apilado `H2D`, `Kernel`, `D2H` y overhead Host/WDDM.
   * `04_throughput_y_eficiencia.png` — Throughput (`MPx/s`) y Eficiencia Paralela (`E = S / P`).
   * `05_distribucion_iteraciones_4k.png` — Boxplot de variabilidad temporal en 4K (`N = 30`).
