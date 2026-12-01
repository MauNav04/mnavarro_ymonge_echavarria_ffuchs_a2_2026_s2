# Módulo FPGA (`fpga/`) — Acelerador Sobel RGBA32 4-Lane @ 100 MHz

Implementación RTL final en SystemVerilog para la tarjeta **Terasic DE1-SoC (`Cyclone V 5CSEMA5F31C6`)** dentro del framework experimental DLP del **Proyecto Grupal 2** (CE 4302 — Arquitectura de Computadores II, TEC).

Procesa imágenes reales en formato `RGBA32` *little-endian* (`[R, G, B, A]`) a **4 píxeles por ciclo** a **100 MHz** con igualdad exacta bit a bit frente al baseline secuencial ($\max|O_{\text{seq}} - O_{\text{fpga}}| = 0$), interfaz **Virtual JTAG (`sld_virtual_jtag`)**, cruce de relojes **CDC 3-FF**, memorias internas **M10K BRAM (`2 × 128 KB`)**, *tiling* automático con halo desde el host y **contador interno de ciclos** sin sesgo de I/O.

---

## 1. Arquitectura de módulos (`rtl/`)

| Archivo | Función dentro del acelerador |
| :--- | :--- |
| `rtl/sobel_isa_pkg.sv` | Define los 7 opcodes del ISA de 4 bits, estados de la FSM (`ST_IDLE`, `ST_CONFIGURED`, `ST_RUN`, `ST_DONE`, `ST_ERROR`), bits de estado y constantes de 4 carriles / BRAM. |
| `rtl/pll_100mhz.sv` | Instancia directa de la primitiva Cyclone V `altera_pll` (`CLOCK_50` 50 MHz → `clk_sys` 100 MHz + `pll_locked`). |
| `rtl/vjtag_wrapper.sv` | Instancia directa de la primitiva Quartus `sld_virtual_jtag` (`sld_ir_width = 4`), sin dependencia de `.qsys`. |
| `rtl/jtag_bridge.sv` | Registro de desplazamiento compartido de 128 bits con longitudes variables por opcode (`1`, `32`, `64`, `128` bits), captura atómica de `status_reg + cycle_count` y sincronizador *toggle* CDC de 3 flip-flops (`tck → clk_sys`). |
| `rtl/sobel_control_fsm.sv` | Decodificador del ISA, verificación de rangos (`1 ≤ W ≤ 3840`, `⌈W/4⌉·H ≤ 8192`) y gestión de punteros auto-incrementales (`wr_ptr`, `rd_ptr`, `out_wr_ptr`). |
| `rtl/cycle_counter.sv` | Contador de ciclos de 32 bits habilitado exclusivamente durante `ST_RUN` para medir el cómputo en silicio sin sesgo de JTAG. |
| `rtl/bram_simple_dp.sv` | Memoria síncrona *Simple Dual-Port* inferida en bloques M10K (`ramstyle = "M10K, no_rw_check"`): `BRAM_IN` y `BRAM_OUT` de `8192 × 128 bits` (`128 KB` / `32,768` píxeles por tile). |
| `rtl/line_buffer_4lane.sv` | Dos *line buffers* M10K (`960 × 128 bits`, soporte hasta ancho `3840`), ventana deslizante `3 × 6` en flip-flops con *zero-padding* en los 4 bordes, enmascarado de carriles cuando `W mod 4 ≠ 0` y vaciado (*flush*) sin riesgos *read-during-write*. |
| `rtl/sobel_core_rgb.sv` | Núcleo Sobel entero segmentado en 2 etapas de *pipeline* (4 instancias en paralelo), aritmética *shift-and-add* (**0 bloques DSP**), magnitud Manhattan saturada a 8 bits y `A = 255`. |
| `rtl/sobel_accelerator_top.sv` | Integra FSM, `cycle_counter`, `BRAM_IN`, `line_buffer_4lane`, `4× sobel_core_rgb` y `BRAM_OUT`. |
| `rtl/top.sv` | Envoltorio físico DE1-SoC con puente de reinicio síncrono (`KEY[0] & pll_locked`) y diagnóstico en LEDs (`LEDR[7] = pll_locked`). |
| `scripts/jtag_sobel_server.tcl` | Servidor TCP persistente (`127.0.0.1:2540`) sobre `quartus_stp.exe` con empaquetado de escrituras (`-no_captured_dr_value`) y modo `--selftest`. |

---

## 2. Conjunto de Instrucciones Mínimo (ISA de 4 bits)

Especificación completa en [`../contexto/ISA_Sobel_FPGA.md`](../contexto/ISA_Sobel_FPGA.md) y diagramas de bloque en [`../contexto/Arquitectura_Bloques_FPGA.md`](../contexto/Arquitectura_Bloques_FPGA.md).

| Opcode (`IR[3:0]`) | Instrucción | Longitud `DR` | Campos y función |
| :---: | :--- | :---: | :--- |
| `4'h0` | `ISA_NOP` | `1 bit` | *Bypass*; mantiene la FSM sin cambios. |
| `4'h1` | `ISA_CONFIG` | `32 bits` | `[31:16]=width`, `[15:0]=height`; reinicia `wr_ptr = rd_ptr = 0`. |
| `4'h2` | `ISA_START` | `1 bit` | Disparo en `v_udr`; limpia datapath/contador e inicia `ST_RUN`. |
| `4'h3` | `ISA_STATUS` | `64 bits` | `[63:32]=status_reg`, `[31:0]=cycle_count` (lectura atómica). |
| `4'h4` | `ISA_WRITE_DATA` | `128 bits` | Escribe `{px3, px2, px1, px0}` en `BRAM_IN[wr_ptr++]`. |
| `4'h5` | `ISA_READ_DATA` | `128 bits` | Lee `{px3, px2, px1, px0}` desde `BRAM_OUT[rd_ptr++]`. |
| `4'hF` | `ISA_RESET` | `1 bit` | Reinicio por software de FSM, punteros y contadores. |

---

## 3. Resultados de síntesis y cierre temporal (Quartus Prime Lite 20.1.1)

Reportes generados en `output_files/top.fit.summary` y `output_files/top.sta.summary`:
- **ALMs:** `1,293 / 32,070` (**4.03%**) | **Registros:** `2,061`
- **M10K BRAM:** `244 / 397` (**61.46%**) | `2,019,328 / 4,065,280` bits (**49.67%**)
- **DSP Blocks:** `1 / 87` (**1.15%** — **0 DSPs** en los 4 núcleos `sobel_core_rgb`)
- **PLLs:** `1 / 6` (50 MHz → **100 MHz**)
- **TimeQuest:** **0 errores, TNS = 0.000 ns** en las 4 esquinas, peor *Setup Slack* = **`+0.505 ns`** ($F_{\max} = \mathbf{105.3\text{ MHz}}$), **CDC MTBF = `1e+09 años`**.

---

## 4. Simulación, compilación y programación desde consola (Windows PowerShell)

Asegura que Quartus y ModelSim estén en el `PATH` de la sesión:

```powershell
$env:PATH = "C:\intelFPGA_lite\20.1\quartus\bin64;C:\intelFPGA_lite\20.1\modelsim_ase\win32aloem;$env:PATH"
```

### 4.1. Simulación RTL en ModelSim-Altera
```powershell
cd proyecto_2\fpga
vlib sim_work
vlog -sv -work sim_work rtl/sobel_isa_pkg.sv rtl/bram_simple_dp.sv rtl/sobel_core_rgb.sv `
    rtl/cycle_counter.sv rtl/sobel_control_fsm.sv rtl/line_buffer_4lane.sv `
    rtl/sobel_accelerator_top.sv rtl/jtag_bridge.sv tb/tb_sobel_4lane.sv tb/tb_jtag_system.sv

vsim -c -do "run -all; quit" sim_work.tb_sobel_4lane    # 17/17 pruebas bit a bit
vsim -c -do "run -all; quit" sim_work.tb_jtag_system    # 8/8 pruebas Virtual JTAG + CDC
```

### 4.2. Compilar bitstream (`output_files/top.sof`) y programar DE1-SoC
```powershell
cd proyecto_2\fpga
quartus_sh --flow compile sobel_fpga -c top
jtagconfig                                               # Verificar @1 SOCVHPS y @2 5CSEMA5
quartus_pgm -c 1 -m jtag -o "p;output_files/top.sof@2"   # Programar FPGA (@2) -> LEDR[7] encendido
```

### 4.3. Validar enlace Virtual JTAG y pruebas en hardware real
Desde `proyecto_2\`:

```powershell
quartus_stp -t fpga\scripts\jtag_sobel_server.tcl --selftest   # Autodiagnóstico 4x4 (14 ciclos)
cmake --build build --target validate_fpga                     # 14/14 pruebas bit a bit en placa
cmake --build build --target benchmark_fpga                    # 64x64, 256x256, 512x512 -> metricas/fpga/
cmake --build build --target run_fpga                          # Imagen real configurada en INPUT_IMAGE
```

---

## 5. Referencias técnicas
- Terasic, *DE1-SoC Development and Education Kit User Manual* (Cyclone V `5CSEMA5F31C6`).
- Intel FPGA, *Virtual JTAG (`altera_virtual_jtag`) IP Core User Guide*.
- Abner2111, [`GuiaJtag`](https://github.com/Abner2111/GuiaJtag) — referencia sugerida del curso CE 4302 para la interfaz Virtual JTAG + Tcl en Quartus.
