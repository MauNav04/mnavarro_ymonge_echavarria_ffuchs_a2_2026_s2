#ifndef SOBEL_DLP_SOBEL_FPGA_HPP
#define SOBEL_DLP_SOBEL_FPGA_HPP

#include "image_rgba.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sobel {

/**
 * @brief Constantes arquitectonicas del acelerador Sobel FPGA 4-Lane (DE1-SoC).
 */
struct FpgaArchConfig {
    static constexpr int kLanes        = 4;
    static constexpr int kMaxWidth     = 3840;
    static constexpr int kBramDepth    = 8192;   ///< Palabras de 128 bits (128 KB)
    static constexpr double kClockMHz  = 100.0;  ///< PLL 50 MHz -> 100 MHz
};

/**
 * @brief Desglose de tiempos y ciclos medidos en la ejecucion FPGA.
 *
 * Separa estrictamente:
 *  - `compute_ms`: tiempo puro en hardware calculado desde `cycle_counter`
 *    (`total_cycles / (clock_mhz * 1000.0)`), libre de sesgos de JTAG.
 *  - `h2d_ms` y `d2h_ms`: sobrecosto de transferencia serial por Virtual JTAG.
 *  - `total_ms`: tiempo pared completo observado en el host (incluye tiling + JTAG).
 */
struct FpgaTimingResult {
    uint64_t total_cycles = 0;
    int      tile_count   = 0;
    double   clock_mhz    = FpgaArchConfig::kClockMHz;
    double   compute_ms   = 0.0;
    double   h2d_ms       = 0.0;
    double   d2h_ms       = 0.0;
    double   total_ms     = 0.0;
};

/**
 * @brief Opciones de conexion hacia el servidor Tcl Virtual JTAG (`quartus_stp.exe`).
 */
struct FpgaConnectionOptions {
    std::string host            = "127.0.0.1";
    int         port            = 2540;
    double      clock_mhz       = FpgaArchConfig::kClockMHz;
    bool        autostart       = true;
    std::string quartus_stp_exe = "";  ///< Vacio -> autodetecta C:\intelFPGA_lite\20.1\...
    std::string tcl_script_path = "";  ///< Vacio -> autodetecta fpga/scripts/jtag_sobel_server.tcl
};

/**
 * @brief Respuesta de un tile individual ejecutado en hardware (o backend simulado).
 */
struct FpgaTileResponse {
    uint32_t status_reg = 0;
    uint32_t cycles     = 0;
    double   h2d_ms     = 0.0;
    double   d2h_ms     = 0.0;
    std::vector<uint8_t> packed_out;  ///< `words * 16` bytes little-endian
};

/**
 * @brief Interfaz abstracta de transporte de tiles (permite probar el motor de
 *        tiling con halo tanto en hardware JTAG real como en modo offline/mock).
 */
using TileExecutorFn = std::function<FpgaTileResponse(
    int tile_w, int tile_h, const std::vector<uint8_t>& packed_in)>;

/**
 * @brief Cliente RAII para el acelerador Sobel FPGA via servidor Tcl Virtual JTAG.
 */
class SobelFpgaClient {
public:
    explicit SobelFpgaClient(const FpgaConnectionOptions& opts = {});
    ~SobelFpgaClient();

    SobelFpgaClient(const SobelFpgaClient&) = delete;
    SobelFpgaClient& operator=(const SobelFpgaClient&) = delete;

    /** @brief Verifica la conexion y retorna descripcion del cable/dispositivo JTAG. */
    std::string ping();

    /** @brief Envia ISA_RESET al acelerador. */
    void reset();

    /** @brief Consulta ISA_STATUS y retorna {status_reg, cycle_count}. */
    void query_status(uint32_t& status_reg, uint32_t& cycle_count);

    /** @brief Ejecuta un unico tile que quepa en BRAM (`ceil(w/4) * h <= 8192`). */
    FpgaTileResponse execute_tile(int tile_w, int tile_h,
                                  const std::vector<uint8_t>& packed_in);

    /** @brief Retorna la frecuencia de reloj configurada (MHz). */
    double clock_mhz() const noexcept;

    /** @brief Retorna la cadena de identificacion del hardware detectado. */
    const std::string& device_description() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief Ejecuta Sobel 3x3 RGBA32 dividiendo automaticamente la imagen en
 *        franjas horizontales (tiles) con halo de 1 fila superior/inferior
 *        para caber en los 128 KB de BRAM_IN / BRAM_OUT con exactitud bit a bit.
 */
void sobel_fpga_into_with_executor(const ImageRGBA& input,
                                   ImageRGBA& output,
                                   const TileExecutorFn& executor,
                                   double clock_mhz = FpgaArchConfig::kClockMHz,
                                   FpgaTimingResult* timing = nullptr);

/**
 * @brief Sobrecarga principal que ejecuta sobre la FPGA fisica DE1-SoC via JTAG.
 */
void sobel_fpga_into(SobelFpgaClient& client,
                     const ImageRGBA& input,
                     ImageRGBA& output,
                     FpgaTimingResult* timing = nullptr);

/**
 * @brief Variante de conveniencia que reserva y retorna la imagen resultante.
 */
ImageRGBA sobel_fpga(SobelFpgaClient& client,
                     const ImageRGBA& input,
                     FpgaTimingResult* timing = nullptr);

}  // namespace sobel

#endif  // SOBEL_DLP_SOBEL_FPGA_HPP
