# CE 4302 — Arquitectura de Computadores II

**Instituto Tecnológico de Costa Rica (TEC)**  
**Escuela de Ingeniería en Computadores**  
**Semestre II — 2026**

### Integrantes del Grupo
* **Fernando Fuchs Mora** (`f.fuchs2002@estudiantec.cr`)
* **Yonathan Josué Monge Sanabria** (`yonathan0146@estudiantec.cr`)
* **Emanuel Chavarría Hernández** (`emchavarria@estudiantec.cr`)
* **Mauro Navarro Obando** (`mauronav006@estudiantec.cr`)

---

## Proyectos del Curso

Este repositorio aloja el código fuente, pruebas automatizadas, métricas de perfilado y artículos científicos (formato IEEE) de los proyectos grupales del curso:

| Proyecto | Tema y Modelos Evaluados | Documentación Principal | Entregables Destacados |
| :--- | :--- | :--- | :--- |
| **Proyecto Grupal 1** | **Modelos Multithreading sobre Arquitecturas Multinúcleo Modernas** (CMP, SMT HW/SW, *Coarse-Grained*, *Fine-Grained* sobre Gray-Scott, Ray Tracing, Heat 2D y Compresión Fractal RGB). | [`proyecto_1/README.md`](proyecto_1/README.md) | Campañas de 200 corridas, perfilado PMU con Linux `perf` e intervalos de confianza al 95%. |
| **Proyecto Grupal 2** | **Framework Experimental de Modelos de Ejecución Data-Level Parallelism (DLP)** — Filtro Sobel 2D `RGBA32` en CPU Secuencial, CPU SIMD (AVX2), GPU SIMT (OpenCL Naive y Tiled 18×18) y **FPGA 4-Lane @ 100 MHz** (Terasic DE1-SoC Cyclone V + ISA 4 bits sobre Virtual JTAG). | [`proyecto_2/README.md`](proyecto_2/README.md) | Guía completa de compilación y pruebas en Windows (CMake/CTest, Quartus, ModelSim), [`proyecto_2/fpga/README.md`](proyecto_2/fpga/README.md) y artículo IEEE [`proyecto_2/contexto/latex/paper.pdf`](proyecto_2/contexto/latex/paper.pdf). |

---

## Navegación Rápida

* **Proyecto 1 (Multithreading / Linux):**
  * Documentación general y resultados: [`proyecto_1/README.md`](proyecto_1/README.md)
  * Problemas implementados: [Gray-Scott](proyecto_1/problems/gray-scott/README.md) · [Ray Tracing](proyecto_1/problems/echavarria/RayTracing/README.md) · [Heat 2D](proyecto_1/problems/heat2d/README.md) · [Compresión Fractal](proyecto_1/problems/mnavarro/fractal-cpp/README.md)
* **Proyecto 2 (Data-Level Parallelism / Windows + DE1-SoC):**
  * Guía de compilación, pruebas CMake/Quartus y solución de problemas: [`proyecto_2/README.md`](proyecto_2/README.md)
  * Arquitectura RTL, simulación ModelSim y programación DE1-SoC: [`proyecto_2/fpga/README.md`](proyecto_2/fpga/README.md)
  * Especificación del ISA mínimo de 4 bits: [`proyecto_2/contexto/ISA_Sobel_FPGA.md`](proyecto_2/contexto/ISA_Sobel_FPGA.md)
  * Artículo técnico en formato IEEE (PDF): [`proyecto_2/contexto/latex/paper.pdf`](proyecto_2/contexto/latex/paper.pdf)
