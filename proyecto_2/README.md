# Proyecto Grupal 2 — Framework Experimental DLP (Sobel RGBA32)

**Curso:** CE 4302 — Arquitectura de Computadores II (Instituto Tecnológico de Costa Rica)

Framework experimental unificado para evaluar cuatro modelos de ejecución **Data-Level Parallelism (DLP)** aplicando detección de bordes **Sobel 3×3 multicanal** sobre imágenes `RGBA32` bajo exactitud estricta bit a bit ($\max |O_{\text{seq}} - O_{\text{par}}| = 0$):

1. **CPU Secuencial** (`sobel_seq`) — Referencia matemática entera en C++17.
2. **CPU SIMD AVX2** (`sobel_simd`) — Vectorización de 256 bits (`16 × int16_t`, factorización algebraica + `_mm_alignr_epi8`).
3. **GPU SIMT OpenCL** (`sobel_gpu`) — Carga dinámica de `OpenCL.dll` con dos kernels: `sobel_rgba_naive` (memoria global coalescente) y `sobel_rgba_tiled` (mosaico `18×18` en memoria local `__local`).
4. **FPGA 4-Lane @ 100 MHz** (`sobel_fpga`) — Acelerador dedicado en SystemVerilog para **Terasic DE1-SoC (`Cyclone V 5CSEMA5F31C6`)** con ISA mínimo de 4 bits sobre Virtual JTAG (`sld_virtual_jtag`), BRAM M10K (`2× 128 KB`), *line buffers* 4K, *tiling* automático con halo de 1 fila y contador interno de ciclos (`cycle_counter`).

---

## Estructura de `proyecto_2/`

```text
proyecto_2/
├── CMakeLists.txt           # Build principal, targets run_*, benchmark_*, validate_*, plot_metrics
├── CMakePresets.json        # Presets listos: `windows` (MinGW Release) y `linux`
├── Makefile                 # Alternativa directa con mingw32-make / make
├── include/                 # Encabezados compartidos (ImageRGBA, Sobel Seq/SIMD/GPU/FPGA)
├── src/
│   ├── image_rgba.cpp       # Contenedor RGBA32, decodificador nativo WIC (JPG/PNG/BMP), FNV-1a
│   ├── secuencial/          # Baseline secuencial (sobel_sequential.cpp, main.cpp)
│   ├── simd/                # Implementación AVX2 / NEON (sobel_simd.cpp, main_simd.cpp)
│   ├── gpu/                 # OpenCL dinámico Naive + Tiled 18x18 (sobel_gpu.cpp, main_gpu.cpp)
│   └── fpga/                # Cliente Winsock2 + motor de tiling con halo (sobel_fpga.cpp, main_fpga.cpp)
├── fpga/
│   ├── sobel_fpga.qpf       # Proyecto Intel Quartus Prime Lite (20.1+)
│   ├── top.qsf / top.sdc    # Pines DE1-SoC y restricciones TimeQuest (CLOCK_50 -> PLL 100 MHz)
│   ├── rtl/                 # Módulos SystemVerilog (4-Lane, BRAM M10K, CDC 3-FF, vJTAG, PLL)
│   ├── tb/                  # Testbenches ModelSim (tb_sobel_4lane.sv, tb_jtag_system.sv)
│   ├── scripts/             # Servidor persistente Tcl Virtual JTAG (jtag_sobel_server.tcl)
│   └── output_files/        # Bitstream compilado (top.sof) y reportes Fitter/TimeQuest
├── tests/                   # Pruebas unitarias automatizadas (CTest)
├── images/
│   ├── input/               # Imágenes reales de entrada (ej. gtr_HQ.jpg)
│   └── output/              # Salidas etiquetadas (<nombre>_{seq,simd,gpu,fpga}.png)
├── metricas/
│   ├── seq/ simd/ gpu/ fpga/# CSVs generados por arquitectura
│   └── graficas/            # 5 gráficas IEEE (.png) + resumen_metricas.txt
├── scripts/
│   ├── plot_metrics.py      # Generador automático de gráficas IEEE desde metricas/ + Quartus
│   └── clean_artifacts.cmake# Limpieza global de images/output/ y metricas/
└── contexto/
    ├── ISA_Sobel_FPGA.md    # Especificación del ISA de 4 bits
    ├── Arquitectura_Bloques_FPGA.md
    └── latex/               # Paper IEEE (paper.tex y paper.pdf)
```

---

## 1. Requisitos previos en Windows (PowerShell)

Antes de correr pruebas en una laptop nueva con Windows, verifica en **PowerShell** que las herramientas estén instaladas y accesibles en el `PATH`:

```powershell
g++ --version            # MinGW-W64 con soporte C++17 y AVX2
mingw32-make --version   # GNU Make de MinGW
cmake --version          # CMake >= 3.20 (soporte para CMakePresets.json)
python --version         # Python 3.10+ (para gráficas IEEE)
python -c "import matplotlib, numpy; print('OK')"
```

Si falta `matplotlib` o `numpy`:

```powershell
pip install matplotlib numpy
```

Para las pruebas en **GPU** y **FPGA**:
- **GPU (OpenCL):** Tener instalados los drivers oficiales de NVIDIA, AMD o Intel (el proyecto carga `OpenCL.dll` dinámicamente en tiempo de ejecución; no requiere SDK extra para compilar).
- **FPGA (DE1-SoC):** Tener instalado **Intel Quartus Prime Lite** (ej. `C:\intelFPGA_lite\20.1\quartus\bin64\`) con el driver **Intel FPGA USB-Blaster II** instalado en el Administrador de Dispositivos de Windows.
  - Si `quartus_sh`, `quartus_pgm`, `quartus_stp` o `jtagconfig` no están en el `PATH` global de la laptop, agrégalos para la sesión actual de PowerShell:
    ```powershell
    $env:PATH = "C:\intelFPGA_lite\20.1\quartus\bin64;C:\intelFPGA_lite\20.1\modelsim_ase\win32aloem;$env:PATH"
    ```
    *(Ajusta `20.1` si la laptop tiene otra versión como `21.1`, `22.1std` o `23.1std`.)*

---

## 2. Compilación y pruebas unitarias (CMake + CTest)

Todos los comandos siguientes se ejecutan desde **`proyecto_2\`** en PowerShell:

```powershell
cd proyecto_2

# 1. Configurar el proyecto (preset Windows MinGW en modo Release -O3 -mavx2)
cmake --preset windows

# 2. Compilar todos los ejecutables y pruebas unitarias en paralelo
cmake --build build -j

# 3. Correr las 4 suites unitarias (Secuencial, SIMD, GPU y Tiling FPGA offline hasta 4K)
ctest --test-dir build --output-on-failure
```

Resultado esperado en `ctest`: **4/4 pruebas aprobadas (`100% tests passed`)**:
- `sobel_sequential_unit_tests`
- `sobel_simd_unit_tests`
- `sobel_gpu_unit_tests`
- `sobel_fpga_halo_tiling_mock` (no requiere placa conectada; verifica el *tiling* con halo desde `1×1` hasta `3840×2160`).

> **Nota sobre `build/` al cambiar de PC:** Si la carpeta `build/` vino copiada de otra computadora con rutas distintas de MinGW, elimínala primero (`Remove-Item -Recurse -Force build`) antes de ejecutar `cmake --preset windows`.

---

## 3. Flujo completo de la FPGA desde consola (Quartus + ModelSim + DE1-SoC)

### 3.1. Simulación RTL en ModelSim-Altera (opcional, sin placa)

Desde `proyecto_2\fpga\`:

```powershell
cd fpga
vlib sim_work

# Compilar RTL + ambos testbenches
vlog -sv -work sim_work rtl/sobel_isa_pkg.sv rtl/bram_simple_dp.sv rtl/sobel_core_rgb.sv `
    rtl/cycle_counter.sv rtl/sobel_control_fsm.sv rtl/line_buffer_4lane.sv `
    rtl/sobel_accelerator_top.sv rtl/jtag_bridge.sv `
    tb/tb_sobel_4lane.sv tb/tb_jtag_system.sv

# Ejecutar testbench del datapath 4-Lane (debe aprobar 17/17)
vsim -c -do "run -all; quit" sim_work.tb_sobel_4lane

# Ejecutar testbench completo Virtual JTAG + CDC asíncrono (debe aprobar 8/8)
vsim -c -do "run -all; quit" sim_work.tb_jtag_system
```

### 3.2. Compilar el proyecto en Quartus desde consola (generar `top.sof`)

Si ya existe `fpga\output_files\top.sof` y no modificaste RTL, puedes saltar al paso **3.3**. Para recompilar desde cero con síntesis, Fitter, ensamblador y análisis de tiempo TimeQuest:

```powershell
cd proyecto_2\fpga
quartus_sh --flow compile sobel_fpga -c top
```

Al finalizar (0 errores), verifica los reportes de recursos y cierre temporal:

```powershell
Get-Content output_files\top.fit.summary
Get-Content output_files\top.sta.summary
```

Valores de referencia esperados: **ALMs ~4%**, **M10K BRAM ~61%**, **DSPs 1/87 (0 en núcleos Sobel)**, **TNS = 0.000 ns**, **Setup Slack > +0.5 ns @ 100 MHz**.

### 3.3. Conectar y programar la Terasic DE1-SoC desde consola

1. Conecta alimentación (`12 V`) y el cable **USB-Blaster II** (puerto USB cuadrado junto al botón rojo) a la laptop, y enciende la placa.
2. Verifica que Windows y Quartus detecten la cadena JTAG (`@1` = `SOCVHPS`, **`@2` = `5CSEMA5` FPGA**):
   ```powershell
   jtagconfig
   ```
   Debes ver una salida similar a:
   ```text
   1) DE-SoC [USB-1]
     4BA00477   SOCVHPS
     02D120DD   5CSE(BA5|MA5)/5CSTFD5D5/..
   ```
3. Programa el bitstream **`top.sof` en el dispositivo `@2`** (la FPGA Cyclone V):
   ```powershell
   cd proyecto_2\fpga
   quartus_pgm -c 1 -m jtag -o "p;output_files/top.sof@2"
   ```
   *(También puedes usar el archivo de cadena guardado: `quartus_pgm -c 1 output_files/top.cdf`, o abrir Quartus Programmer en modo gráfico y cargar `output_files/top.sof` sobre `5CSEMA5`.)*
4. **Verificación física inmediata en los LEDs de la placa:**
   - **`LEDR[7]` debe quedar encendido fijo** → confirma que `pll_100mhz` enganchó correctamente a **100 MHz** (`pll_locked = 1`).
   - **`KEY[0]`** funciona como reinicio síncrono manual (activo en bajo).

### 3.4. Autodiagnóstico rápido del enlace Virtual JTAG

Desde `proyecto_2\`:

```powershell
quartus_stp -t fpga\scripts\jtag_sobel_server.tcl --selftest
```

Debe imprimir `SELFTEST PASS` con `14 ciclos` exactos en una matriz `4×4` de borde vertical.

> **Importante:** `sobel_fpga.exe` lanza `quartus_stp.exe` automáticamente en segundo plano y busca el ejecutable en `QUARTUS_STP`, `C:\intelFPGA_lite\{20.1,21.1,22.1std,23.1std,24.1std}\quartus\bin64\` o el `PATH`. Si en la otra laptop Quartus está en una ruta distinta, define la variable antes de ejecutar:
> ```powershell
> $env:QUARTUS_STP = "D:\ruta\a\quartus\bin64\quartus_stp.exe"
> ```

---

## 4. Ejecutar pruebas sobre una imagen real (4 arquitecturas)

1. Coloca la imagen real (`.jpg`, `.png` o `.bmp`) en `proyecto_2\images\input\` (por ejemplo, `gtr_HQ.jpg`).
2. Desde `proyecto_2\`, selecciona la imagen en CMake (**importante en PowerShell: envuelve `-DINPUT_IMAGE=...` entre comillas dobles** para que PowerShell no separe la extensión `.jpg`):

```powershell
cd proyecto_2

# Opcional: limpiar todas las salidas y CSVs previos antes de iniciar una campaña nueva
cmake --build build --target clean_artifacts

# Fijar la imagen de entrada (resolución nativa)
cmake -B build "-DINPUT_IMAGE=gtr_HQ.jpg"
```

3. Ejecuta cada arquitectura (cada target limpia automáticamente **solo** las salidas y CSVs previos de su propio backend):

```powershell
cmake --build build --target run_seq    # -> images/output/gtr_HQ_seq.png  y metricas/seq/gtr_HQ_seq.csv
cmake --build build --target run_simd   # -> images/output/gtr_HQ_simd.png y metricas/simd/gtr_HQ_simd.csv
cmake --build build --target run_gpu    # -> images/output/gtr_HQ_gpu.png  y metricas/gpu/gtr_HQ_gpu.csv
cmake --build build --target run_fpga   # -> images/output/gtr_HQ_fpga.png y metricas/fpga/gtr_HQ_fpga.csv
```

> **Nota de tiempo en `run_fpga`:** El cómputo interno en la DE1-SoC dura pocos milisegundos (`24.08 ms` en `3240×2160`), pero la descarga `D2H` por Virtual JTAG sobre USB toma varios minutos en imágenes 4K (`~10 min` para `7 MPix`). Para una prueba rápida en vivo con FPGA (< 20 s), usa una imagen de ~`512×512` o ejecuta `validate_fpga` / `benchmark_fpga`.

4. Verifica que todas las imágenes en `images/output/` coincidan byte a byte:

```powershell
Get-FileHash images\output\gtr_HQ_*.png -Algorithm SHA256
```

Todos los hashes `SHA256` de `seq`, `simd`, `gpu` y `fpga` deben ser **exactamente iguales**.

---

## 5. Validaciones extendidas y benchmarks multi-resolución

Desde `proyecto_2\`:

```powershell
# Validaciones bit a bit contra CPU Secuencial
cmake --build build --target validate_gpu   # 42 comprobaciones (Seq vs SIMD vs GPU Naive/Tiled)
cmake --build build --target validate_fpga  # 14 comprobaciones reales en la DE1-SoC

# Benchmarks sintéticos deterministas multi-resolución -> metricas/<backend>/
cmake --build build --target benchmark_seq   # 512x512, 1920x1080, 3840x2160
cmake --build build --target benchmark_simd  # 512x512, 1920x1080, 3840x2160
cmake --build build --target benchmark_gpu   # 512x512, 1920x1080, 3840x2160 (Naive + Tiled)
cmake --build build --target benchmark_fpga  # 64x64, 256x256, 512x512 en DE1-SoC
```

También puedes invocar los binarios directamente con opciones avanzadas (por ejemplo, cambiar repeticiones, puerto JTAG o ruta de `quartus_stp`):

```powershell
.\build\sobel_simd.exe --input gtr_HQ.jpg --warmup 5 --runs 20
.\build\sobel_gpu.exe  --list-devices
.\build\sobel_gpu.exe  --input gtr_HQ.jpg --device 0 --runs 10
.\build\sobel_fpga.exe --width 512 --height 512 --save bin\demo_512
.\build\sobel_fpga.exe --validate --quartus-stp "C:\intelFPGA_lite\20.1\quartus\bin64\quartus_stp.exe"
```

---

## 6. Generación automática de gráficas IEEE

Una vez ejecutados los backends deseados, genera las 5 gráficas y la tabla consolidada en `metricas/graficas/` (limpia automáticamente gráficas anteriores):

```powershell
cmake --build build --target plot_metrics
```

Archivos generados en `proyecto_2\metricas\graficas\`:
- `01_comparativa_tiempos_speedup.png` — Cómputo puro vs. total con I/O y *speedup*.
- `02_throughput_y_eficiencia.png` — *Throughput* (`MPix/s`) y eficiencia por ciclo (`px/ciclo`).
- `03_desglose_io_gpu_vs_fpga.png` — Cuello de botella `H2D` / cómputo / `D2H` (PCIe vs. Virtual JTAG).
- `04_fpga_perfilado_y_recursos.png` — Recursos reales de Quartus (`ALMs`, `M10K`, `DSPs`, `Fmax`, `MTBF`) + escalabilidad/halo.
- `05_eficiencia_paralela_y_ancho_banda.png` — Eficiencia paralela ($E = S/P$) y ancho de banda efectivo ($B_{\text{eff}}$ frente al pico GDDR6).
- `resumen_metricas.txt` — Tabla consolidada lista para el informe (incluye cómputo, total, `MPix/s`, ancho de banda efectivo $B_{\text{eff}}$, *speedup*, eficiencia paralela $E = S/P$ y `px/ciclo`).

*(Si la laptop de pruebas tiene un CPU con frecuencia nominal distinta a 3.8 GHz, pasa `--cpu-ghz` manualmente: `python scripts\plot_metrics.py --root . --cpu-ghz 4.2`.)*

---

## 7. Compilación del paper IEEE (LaTeX)

Requiere TeX Live / MiKTeX (`pdflatex`). Desde `proyecto_2\contexto\latex\`:

```powershell
cd proyecto_2\contexto\latex
pdflatex -interaction=nonstopmode paper.tex
pdflatex -interaction=nonstopmode paper.tex
```

El PDF final se genera en [`contexto/latex/paper.pdf`](contexto/latex/paper.pdf).

---

## 8. Documentación técnica y créditos

- **Módulo FPGA (RTL, ModelSim, Quartus y Virtual JTAG):** [`fpga/README.md`](fpga/README.md)
- **Especificación del ISA mínimo de 4 bits:** [`contexto/ISA_Sobel_FPGA.md`](contexto/ISA_Sobel_FPGA.md)
- **Diagramas de bloques de la arquitectura FPGA:** [`contexto/Arquitectura_Bloques_FPGA.md`](contexto/Arquitectura_Bloques_FPGA.md)
- **Paper IEEE compilado:** [`contexto/latex/paper.pdf`](contexto/latex/paper.pdf)
- **Referencia Virtual JTAG sugerida por el curso:** [Abner2111/GuiaJtag](https://github.com/Abner2111/GuiaJtag)

---

## 9. Solución de problemas frecuentes en otra laptop Windows

| Síntoma | Causa probable | Solución |
| :--- | :--- | :--- |
| `CMake Warning: Ignoring extra path ".jpg"` | PowerShell dividió `-DINPUT_IMAGE=gtr_HQ.jpg` en dos argumentos. | Usar comillas: `cmake -B build "-DINPUT_IMAGE=gtr_HQ.jpg"`. |
| `jtagconfig` no lista `DE-SoC` | Cable desconectado, placa apagada o falta driver USB-Blaster II. | Instalar el driver desde `C:\intelFPGA_lite\20.1\quartus\drivers\usb-blaster-ii` en el Administrador de Dispositivos. |
| `quartus_pgm` falla al programar `@1` | En la DE1-SoC, `@1` es el procesador ARM HPS (`SOCVHPS`). | Programar siempre en **`@2`**: `quartus_pgm -c 1 -m jtag -o "p;output_files/top.sof@2"`. |
| `sobel_fpga` no encuentra `quartus_stp.exe` | Quartus instalado en otra unidad/versión no listada en `PATH`. | Definir `$env:QUARTUS_STP = "<ruta>\quartus_stp.exe"` o usar `--quartus-stp`. |
| `sobel_fpga` falla al abrir puerto TCP `2540` | Quedó una instancia previa de `quartus_stp.exe` colgada o bloqueo de firewall local. | Cerrar procesos previos (`Stop-Process -Name quartus_stp -Force`) o usar `--port 2541`. |
| `sobel_gpu` elige GPU integrada en lugar de dedicada | La laptop tiene iGPU + dGPU (ej. Intel/AMD + NVIDIA). | Listar dispositivos con `.\build\sobel_gpu.exe --list-devices` y seleccionar con `--device <índice>`. |
