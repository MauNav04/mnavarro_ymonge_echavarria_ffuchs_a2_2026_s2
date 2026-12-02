#include "image_rgba.hpp"
#include "sobel_fpga.hpp"
#include "sobel_sequential.hpp"
#include "sobel_simd.hpp"

#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double measure_seq_ms(const sobel::ImageRGBA& in, sobel::ImageRGBA& out, int runs = 5) {
    sobel::sobel_sequential_into(in, out);  // Warmup
    double sum = 0.0;
    for (int i = 0; i < runs; ++i) {
        const auto t0 = Clock::now();
        sobel::sobel_sequential_into(in, out);
        const auto t1 = Clock::now();
        sum += std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    return sum / static_cast<double>(runs);
}

double measure_simd_ms(const sobel::ImageRGBA& in, sobel::ImageRGBA& out, int runs = 5) {
    sobel::sobel_simd_into(in, out);  // Warmup
    double sum = 0.0;
    for (int i = 0; i < runs; ++i) {
        const auto t0 = Clock::now();
        sobel::sobel_simd_into(in, out);
        const auto t1 = Clock::now();
        sum += std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    return sum / static_cast<double>(runs);
}

// Emulador offline de un tile FPGA (ejecuta sobel_sequential + formula exacta de ciclos)
sobel::FpgaTileResponse mock_fpga_tile(int tile_w, int tile_h,
                                       const std::vector<uint8_t>& packed_in) {
    const int wpr = (tile_w + 3) / 4;
    const std::size_t row_bytes_src = static_cast<std::size_t>(tile_w) * 4U;
    const std::size_t row_bytes_pad = static_cast<std::size_t>(wpr) * 16U;

    sobel::ImageRGBA tile_img(tile_w, tile_h);
    for (int y = 0; y < tile_h; ++y) {
        std::memcpy(tile_img.data.data() + static_cast<std::size_t>(y) * row_bytes_src,
                    packed_in.data() + static_cast<std::size_t>(y) * row_bytes_pad,
                    row_bytes_src);
    }

    const sobel::ImageRGBA tile_out = sobel::sobel_sequential(tile_img);

    sobel::FpgaTileResponse resp{};
    resp.status_reg = 0x00000068U;
    resp.cycles = static_cast<uint32_t>((tile_h + 1) * (wpr + 1) + 4);
    resp.packed_out.assign(static_cast<std::size_t>(tile_h) * row_bytes_pad, 0);
    for (int y = 0; y < tile_h; ++y) {
        std::memcpy(resp.packed_out.data() + static_cast<std::size_t>(y) * row_bytes_pad,
                    tile_out.data.data() + static_cast<std::size_t>(y) * row_bytes_src,
                    row_bytes_src);
    }
    return resp;
}

int run_mock_tile_suite() {
    std::cout << "=== Verificacion Offline del Motor de Tiling con Halo (1x1 hasta 4K) ===\n";
    struct Case { int w; int h; const char* name; };
    const Case cases[] = {
        {1, 1, "Minimo 1x1"},
        {7, 5, "No multiplo 7x5"},
        {13, 9, "No multiplo 13x9"},
        {64, 64, "Tile unico 64x64"},
        {512, 64, "Tile max exacto 512x64"},
        {512, 65, "Multi-tile 512x65 (2 tiles + halo)"},
        {512, 512, "Full 512x512 (9 tiles + halo)"},
        {1920, 1080, "Full 1080p (72 tiles + halo)"},
        {3840, 2160, "Full 4K (360 tiles + halo)"},
    };

    int failures = 0;
    for (const auto& c : cases) {
        const sobel::ImageRGBA in = sobel::make_deterministic_pattern(c.w, c.h, 42);
        const sobel::ImageRGBA ref = sobel::sobel_sequential(in);
        sobel::ImageRGBA got(c.w, c.h);
        sobel::FpgaTimingResult t{};
        sobel::sobel_fpga_into_with_executor(in, got, mock_fpga_tile, 100.0, &t);
        const sobel::DiffMetrics diff = sobel::compare_images(ref, got);

        const double q_mpx = (static_cast<double>(c.w) * c.h) / (t.compute_ms * 1000.0);
        std::cout << (diff.exact_match() ? "[PASS] " : "[FAIL] ")
                  << std::left << std::setw(36) << c.name
                  << " | tiles=" << std::right << std::setw(3) << t.tile_count
                  << " | ciclos=" << std::setw(7) << t.total_cycles
                  << " | T_hw=" << std::fixed << std::setprecision(3) << std::setw(7) << t.compute_ms << " ms"
                  << " | Q_hw=" << std::setprecision(1) << std::setw(5) << q_mpx << " MPx/s"
                  << " | max_diff=" << static_cast<int>(diff.max_abs_diff) << "\n";
        if (!diff.exact_match()) {
            ++failures;
        }
    }

    if (failures == 0) {
        std::cout << "[OK] Tiling con halo validado bit a bit en todas las resoluciones hasta 4K.\n";
    }
    return failures == 0 ? 0 : 1;
}

int run_validation_suite(sobel::SobelFpgaClient& client) {
    struct ValCase {
        std::string name;
        sobel::ImageRGBA img;
    };

    std::vector<ValCase> cases;
    cases.push_back({"Minimo 1x1", sobel::make_deterministic_pattern(1, 1, 42)});
    cases.push_back({"Pequeno 2x2", sobel::make_deterministic_pattern(2, 2, 42)});
    cases.push_back({"Impulso 3x3", sobel::make_impulse_image(3, 3, 1, 1, 10, 20, 30)});
    cases.push_back({"Borde vertical 4x4", sobel::make_vertical_edge_image(4, 4)});
    cases.push_back({"Fila unica 5x1", sobel::make_deterministic_pattern(5, 1, 42)});
    cases.push_back({"Columna unica 1x5", sobel::make_deterministic_pattern(1, 5, 42)});
    cases.push_back({"No multiplo 7x5", sobel::make_deterministic_pattern(7, 5, 99)});
    cases.push_back({"No multiplo 13x9", sobel::make_deterministic_pattern(13, 9, 77)});
    cases.push_back({"Constante 16x16", sobel::make_constant_image(16, 16, 100, 150, 200)});
    cases.push_back({"Borde vertical 16x16", sobel::make_vertical_edge_image(16, 16)});
    cases.push_back({"Borde horizontal 16x16", sobel::make_horizontal_edge_image(16, 16)});
    cases.push_back({"Canal G aislado 16x16", sobel::make_isolated_channel_image(16, 16, 1, 180)});
    cases.push_back({"Determinista 64x64", sobel::make_deterministic_pattern(64, 64, 42)});
    cases.push_back({"Multi-tile halo 256x140", sobel::make_deterministic_pattern(256, 140, 42)});

    std::cout << "=== Validacion Hardware Real DE1-SoC (" << client.device_description()
              << ") @ " << client.clock_mhz() << " MHz ===\n";

    int failures = 0;
    for (const auto& c : cases) {
        const sobel::ImageRGBA ref = sobel::sobel_sequential(c.img);
        sobel::ImageRGBA got(c.img.width, c.img.height);
        sobel::FpgaTimingResult t{};
        sobel::sobel_fpga_into(client, c.img, got, &t);
        const sobel::DiffMetrics diff = sobel::compare_images(ref, got);

        std::cout << (diff.exact_match() ? "[PASS] " : "[FAIL] ")
                  << std::left << std::setw(26) << c.name
                  << " | " << std::right << std::setw(3) << c.img.width << "x" << std::left << std::setw(3) << c.img.height
                  << " | tiles=" << std::right << std::setw(2) << t.tile_count
                  << " | ciclos=" << std::setw(6) << t.total_cycles
                  << " | T_hw=" << std::fixed << std::setprecision(4) << t.compute_ms << " ms"
                  << " | JTAG=" << std::setprecision(1) << (t.h2d_ms + t.d2h_ms) << " ms"
                  << " | max_diff=" << static_cast<int>(diff.max_abs_diff)
                  << " | MAE=" << std::setprecision(4) << diff.mae << "\n";

        if (!diff.exact_match()) {
            ++failures;
        }
    }

    std::cout << "\nResumen: " << (cases.size() - static_cast<std::size_t>(failures))
              << "/" << cases.size() << " pruebas bit a bit aprobadas.\n";
    return failures == 0 ? 0 : 1;
}

int run_benchmark(sobel::SobelFpgaClient& client, const std::string& csv_path,
                  bool full_res, bool no_clean) {
    struct Res { int w; int h; };
    std::vector<Res> resolutions = {
        {64, 64},
        {256, 256},
        {512, 512},
    };
    if (full_res) {
        resolutions.push_back({1920, 1080});
        resolutions.push_back({3840, 2160});
    }

    if (!no_clean) {
        sobel::clean_backend_outputs("fpga");
    }

    const std::string final_csv = csv_path.empty()
        ? sobel::make_metrics_csv_path("fpga", "benchmark_fpga.csv")
        : csv_path;

    std::cout << "=== Benchmark Real: Secuencial vs SIMD vs FPGA 4-Lane ("
              << client.clock_mhz() << " MHz) ===\n";
    std::cout << std::left << std::setw(12) << "Resolucion"
              << std::right << std::setw(10) << "Seq(ms)"
              << std::setw(10) << "SIMD(ms)"
              << std::setw(12) << "FPGA_HW(ms)"
              << std::setw(12) << "JTAG(ms)"
              << std::setw(11) << "Ciclos"
              << std::setw(10) << "S_hw"
              << std::setw(12) << "Q_hw(MPx/s)"
              << std::setw(9) << "Match" << "\n";
    std::cout << std::string(98, '-') << "\n";

    std::ofstream csv(final_csv);
    if (csv) {
        csv << "source,resolution,width,height,pixels,tiles,clock_mhz,seq_ms,simd_ms,"
               "fpga_compute_ms,fpga_h2d_ms,fpga_d2h_ms,fpga_total_ms,fpga_cycles,"
               "speedup_hw_vs_seq,throughput_hw_mpx_s,efficiency_hw_4lane,exact_match\n";
    }

    int failures = 0;
    for (const auto& r : resolutions) {
        const sobel::ImageRGBA in = sobel::make_deterministic_pattern(r.w, r.h, 42);
        sobel::ImageRGBA out_seq(r.w, r.h);
        sobel::ImageRGBA out_simd(r.w, r.h);
        sobel::ImageRGBA out_fpga(r.w, r.h);

        const double seq_ms = measure_seq_ms(in, out_seq, 5);
        const double simd_ms = measure_simd_ms(in, out_simd, 5);

        sobel::FpgaTimingResult t{};
        sobel::sobel_fpga_into(client, in, out_fpga, &t);
        const sobel::DiffMetrics diff = sobel::compare_images(out_seq, out_fpga);

        const uint64_t pixels = static_cast<uint64_t>(r.w) * static_cast<uint64_t>(r.h);
        const double s_hw = seq_ms / t.compute_ms;
        const double q_hw = static_cast<double>(pixels) / (t.compute_ms * 1000.0);
        const double eff_hw = s_hw / static_cast<double>(sobel::FpgaArchConfig::kLanes);

        const std::string res_str = std::to_string(r.w) + "x" + std::to_string(r.h);
        std::cout << std::left << std::setw(12) << res_str
                  << std::right << std::fixed
                  << std::setprecision(3) << std::setw(10) << seq_ms
                  << std::setprecision(3) << std::setw(10) << simd_ms
                  << std::setprecision(4) << std::setw(12) << t.compute_ms
                  << std::setprecision(1) << std::setw(12) << (t.h2d_ms + t.d2h_ms)
                  << std::setw(11) << t.total_cycles
                  << std::setprecision(2) << std::setw(9) << s_hw << "x"
                  << std::setprecision(1) << std::setw(12) << q_hw
                  << std::setw(9) << (diff.exact_match() ? "EXACT" : "DIFF") << "\n";

        if (csv) {
            csv << "synthetic," << res_str << "," << r.w << "," << r.h << "," << pixels << ","
                << t.tile_count << "," << t.clock_mhz << ","
                << std::fixed << std::setprecision(6)
                << seq_ms << "," << simd_ms << ","
                << t.compute_ms << "," << t.h2d_ms << "," << t.d2h_ms << ","
                << t.total_ms << "," << t.total_cycles << ","
                << s_hw << "," << q_hw << "," << eff_hw << ","
                << (diff.exact_match() ? 1 : 0) << "\n";
        }
        if (!diff.exact_match()) {
            ++failures;
        }
    }

    std::cout << "\n  -> CSV guardado: " << final_csv << "\n";
    return failures == 0 ? 0 : 1;
}

void print_usage() {
    std::cout << "Uso: sobel_fpga [opciones]\n"
              << "  --input <archivo>      Procesa imagen real en resolucion nativa (images/input/<archivo> o ruta)\n"
              << "                         Guarda images/output/<nombre>_fpga.png y metricas/fpga/<nombre>_fpga.csv\n"
              << "  --validate             Ejecuta bateria de 14 pruebas bit a bit en la DE1-SoC\n"
              << "  --benchmark            Mide Seq vs SIMD vs FPGA (64x64, 256x256, 512x512) -> metricas/fpga/\n"
              << "  --full-res             Incluye 1920x1080 y 3840x2160 en --benchmark\n"
              << "  --csv <archivo.csv>    Ruta explicita del CSV de salida\n"
              << "  --width W --height H   Ejecuta una resolucion sintetica puntual y valida contra Seq\n"
              << "  --save <prefijo>       Guarda PNGs de entrada y salida FPGA (modo sintetico)\n"
              << "  --mock-tile-test       Valida el motor de tiling (hasta 4K) sin placa fisica\n"
              << "  --no-clean             No elimina salidas previas de fpga antes de escribir\n"
              << "  --port <p>             Puerto TCP del servidor Tcl (default: 2540)\n"
              << "  --no-autostart         No lanza quartus_stp.exe automaticamente\n"
              << "  --quartus-stp <ruta>   Ruta explicita a quartus_stp.exe\n"
              << "  --tcl-script <ruta>    Ruta explicita a jtag_sobel_server.tcl\n"
              << "  --clock-mhz <f>        Frecuencia de clk_sys en MHz (default: 100.0)\n";
}

}  // namespace

int main(int argc, char** argv) {
    sobel::FpgaConnectionOptions opts{};
    bool do_validate = false;
    bool do_benchmark = false;
    bool do_mock = false;
    bool full_res = false;
    bool no_clean = false;
    int width = 0;
    int height = 0;
    std::string input_image;
    std::string save_prefix;
    std::string csv_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--validate") {
            do_validate = true;
        } else if (arg == "--benchmark") {
            do_benchmark = true;
        } else if (arg == "--full-res") {
            full_res = true;
        } else if (arg == "--mock-tile-test") {
            do_mock = true;
        } else if (arg == "--no-clean") {
            no_clean = true;
        } else if (arg == "--no-autostart") {
            opts.autostart = false;
        } else if (arg == "--input" && i + 1 < argc) {
            input_image = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            opts.port = std::stoi(argv[++i]);
        } else if (arg == "--host" && i + 1 < argc) {
            opts.host = argv[++i];
        } else if (arg == "--quartus-stp" && i + 1 < argc) {
            opts.quartus_stp_exe = argv[++i];
        } else if (arg == "--tcl-script" && i + 1 < argc) {
            opts.tcl_script_path = argv[++i];
        } else if (arg == "--clock-mhz" && i + 1 < argc) {
            opts.clock_mhz = std::stod(argv[++i]);
        } else if (arg == "--width" && i + 1 < argc) {
            width = std::stoi(argv[++i]);
        } else if (arg == "--height" && i + 1 < argc) {
            height = std::stoi(argv[++i]);
        } else if (arg == "--save" && i + 1 < argc) {
            save_prefix = argv[++i];
        } else if (arg == "--csv" && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else {
            std::cerr << "Argumento no reconocido: " << arg << "\n";
            print_usage();
            return 1;
        }
    }

    try {
        if (do_mock) {
            return run_mock_tile_suite();
        }

        sobel::SobelFpgaClient client(opts);
        client.reset();

        if (do_validate) {
            return run_validation_suite(client);
        }
        if (do_benchmark) {
            return run_benchmark(client, csv_path, full_res, no_clean);
        }

        if (!input_image.empty()) {
            const std::string in_path = sobel::resolve_input_image_path(input_image);
            const std::string stem = sobel::image_stem(in_path);
            const sobel::ImageRGBA in = sobel::load_image(in_path);

            if (!no_clean) {
                sobel::clean_backend_outputs("fpga");
            }

            sobel::ImageRGBA ref(in.width, in.height);
            sobel::ImageRGBA simd_tmp(in.width, in.height);
            const double seq_ms = measure_seq_ms(in, ref, 3);
            const double simd_ms = measure_simd_ms(in, simd_tmp, 3);

            sobel::ImageRGBA got(in.width, in.height);
            sobel::FpgaTimingResult t{};
            sobel::sobel_fpga_into(client, in, got, &t);
            const sobel::DiffMetrics diff = sobel::compare_images(ref, got);

            const uint64_t pixels = static_cast<uint64_t>(in.width) * static_cast<uint64_t>(in.height);
            const double s_hw = seq_ms / t.compute_ms;
            const double q_hw = static_cast<double>(pixels) / (t.compute_ms * 1000.0);
            const double eff_hw = s_hw / static_cast<double>(sobel::FpgaArchConfig::kLanes);

            std::cout << "=== Sobel RGBA32 FPGA DE1-SoC (Imagen Real) ===\n"
                      << "  Dispositivo : " << client.device_description() << "\n"
                      << "  Entrada     : " << in_path << " (" << in.width << "x" << in.height
                      << ", " << t.tile_count << " tiles)\n"
                      << "  Ciclos HW   : " << t.total_cycles << " @ " << t.clock_mhz << " MHz\n"
                      << "  Tiempo HW   : " << std::fixed << std::setprecision(4) << t.compute_ms
                      << " ms (Q_hw = " << std::setprecision(1) << q_hw << " MPix/s | S_hw = "
                      << std::setprecision(2) << s_hw << "x vs Seq " << std::setprecision(2) << seq_ms << " ms)\n"
                      << "  JTAG H2D/D2H: " << std::setprecision(2) << t.h2d_ms << " ms / " << t.d2h_ms << " ms\n"
                      << "  Total Host  : " << std::setprecision(2) << t.total_ms << " ms\n"
                      << "  Exactitud   : " << (diff.exact_match() ? "EXACT (max_diff=0)" : "MISMATCH")
                      << " | MAE=" << std::setprecision(6) << diff.mae << "\n";

            const std::string out_png = sobel::make_output_image_path(stem, "fpga");
            if (sobel::save_png(out_png, got)) {
                std::cout << "  -> Imagen guardada: " << out_png << "\n";
            } else {
                std::cerr << "[ERROR] No se pudo guardar " << out_png << "\n";
                return 1;
            }

            const std::string final_csv = csv_path.empty()
                ? sobel::make_metrics_csv_path("fpga", stem + "_fpga.csv")
                : csv_path;
            std::ofstream csv(final_csv);
            if (csv) {
                csv << "source,resolution,width,height,pixels,tiles,clock_mhz,seq_ms,simd_ms,"
                       "fpga_compute_ms,fpga_h2d_ms,fpga_d2h_ms,fpga_total_ms,fpga_cycles,"
                       "speedup_hw_vs_seq,throughput_hw_mpx_s,efficiency_hw_4lane,exact_match\n";
                csv << stem << "," << in.width << "x" << in.height << ","
                    << in.width << "," << in.height << "," << pixels << ","
                    << t.tile_count << "," << t.clock_mhz << ","
                    << std::fixed << std::setprecision(6)
                    << seq_ms << "," << simd_ms << ","
                    << t.compute_ms << "," << t.h2d_ms << "," << t.d2h_ms << ","
                    << t.total_ms << "," << t.total_cycles << ","
                    << s_hw << "," << q_hw << "," << eff_hw << ","
                    << (diff.exact_match() ? 1 : 0) << "\n";
                std::cout << "  -> CSV guardado   : " << final_csv << "\n";
            }
            return diff.exact_match() ? 0 : 1;
        }

        if (width <= 0 || height <= 0) {
            width = 64;
            height = 64;
        }

        const sobel::ImageRGBA in = sobel::make_deterministic_pattern(width, height, 42);
        const sobel::ImageRGBA ref = sobel::sobel_sequential(in);
        sobel::ImageRGBA got(width, height);
        sobel::FpgaTimingResult t{};
        sobel::sobel_fpga_into(client, in, got, &t);
        const sobel::DiffMetrics diff = sobel::compare_images(ref, got);

        const double q_hw = (static_cast<double>(width) * height) / (t.compute_ms * 1000.0);
        std::cout << "FPGA DE1-SoC (" << client.device_description() << ")\n"
                  << "  Resolucion : " << width << "x" << height << " (" << t.tile_count << " tiles)\n"
                  << "  Ciclos HW  : " << t.total_cycles << " @ " << t.clock_mhz << " MHz\n"
                  << "  Tiempo HW  : " << std::fixed << std::setprecision(4) << t.compute_ms
                  << " ms (Q_hw = " << std::setprecision(1) << q_hw << " MPix/s)\n"
                  << "  JTAG H2D   : " << std::setprecision(2) << t.h2d_ms << " ms\n"
                  << "  JTAG D2H   : " << std::setprecision(2) << t.d2h_ms << " ms\n"
                  << "  Total Host : " << std::setprecision(2) << t.total_ms << " ms\n"
                  << "  Exactitud  : " << (diff.exact_match() ? "EXACT (max_diff=0)" : "MISMATCH")
                  << " | MAE=" << std::setprecision(6) << diff.mae << "\n";

        if (!save_prefix.empty()) {
            const std::string in_png = save_prefix + "_input.png";
            const std::string out_png = save_prefix + "_fpga_output.png";
            sobel::save_png(in_png, in);
            sobel::save_png(out_png, got);
            std::cout << "  PNGs       : " << in_png << " , " << out_png << "\n";
        }

        return diff.exact_match() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "[ERROR] " << e.what() << "\n";
        return 1;
    }
}
