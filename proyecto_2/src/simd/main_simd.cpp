#include "image_rgba.hpp"
#include "sobel_sequential.hpp"
#include "sobel_simd.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

namespace {

struct CliOptions {
    int width = 0;
    int height = 0;
    int runs = 5;
    int warmup = 1;
    std::string input_image;
    std::string save_prefix;
    std::string csv_path;
    bool skip_seq = false;
    bool no_clean = false;
    bool show_help = false;
};

struct Resolution {
    int width;
    int height;
};

struct TimingStats {
    double mean_ms = 0.0;
    double min_ms = 0.0;
    double std_ms = 0.0;
    double mpixels_per_sec = 0.0;
};

struct SimdRow {
    std::string source;
    int width = 0;
    int height = 0;
    TimingStats simd;
    double seq_ms = 0.0;
    double speedup = 1.0;
    bool exact_match = true;
    uint64_t checksum = 0;
};

void print_usage(const char* prog) {
    std::cout << "Uso: " << prog << " [opciones]\n"
              << "  Sin --input ni --width/--height ejecuta la bateria: 512x512, 1920x1080 y 3840x2160.\n\n"
              << "Opciones:\n"
              << "  --input <archivo> Imagen real (nombre en images/input/ o ruta completa)\n"
              << "                    Guarda en images/output/<nombre>_simd.png y metricas/simd/<nombre>_simd.csv\n"
              << "  --width <W>       Ancho de imagen sintetica personalizado\n"
              << "  --height <H>      Alto de imagen sintetica personalizado\n"
              << "  --runs <N>        Repeticiones medidas (default: 5)\n"
              << "  --warmup <K>      Corridas de calentamiento (default: 1)\n"
              << "  --csv <ruta>      Exporta CSV en ruta explicita (default: metricas/simd/...)\n"
              << "  --save <prefijo>  Guarda <prefijo>_input.png y <prefijo>_simd_output.png\n"
              << "  --simd-only       Omite la comparacion temporal contra el baseline secuencial\n"
              << "  --no-clean        No elimina salidas previas de simd antes de escribir\n"
              << "  --help            Muestra esta ayuda\n";
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto need_val = [&](const std::string& flag) -> const char* {
            if (i + 1 >= argc) {
                std::cerr << "Error: falta valor para " << flag << "\n";
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            opts.show_help = true;
            return true;
        } else if (arg == "--input") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.input_image = v;
        } else if (arg == "--width") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.width = std::stoi(v);
        } else if (arg == "--height") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.height = std::stoi(v);
        } else if (arg == "--runs") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.runs = std::stoi(v);
        } else if (arg == "--warmup") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.warmup = std::stoi(v);
        } else if (arg == "--save") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.save_prefix = v;
        } else if (arg == "--csv") {
            const char* v = need_val(arg);
            if (!v) return false;
            opts.csv_path = v;
        } else if (arg == "--simd-only") {
            opts.skip_seq = true;
        } else if (arg == "--no-clean") {
            opts.no_clean = true;
        } else {
            std::cerr << "Argumento desconocido: " << arg << "\n";
            return false;
        }
    }

    if ((opts.width > 0) != (opts.height > 0)) {
        std::cerr << "Error: debes especificar tanto --width como --height.\n";
        return false;
    }
    if (opts.runs <= 0 || opts.warmup < 0) {
        std::cerr << "Error: --runs debe ser > 0 y --warmup >= 0.\n";
        return false;
    }
    return true;
}

uint64_t fnv1a_checksum(const sobel::ImageRGBA& img) {
    uint64_t hash = 14695981039346656037ULL;
    for (const uint8_t b : img.data) {
        hash ^= b;
        hash *= 1099511628211ULL;
    }
    return hash;
}

template <typename Fn>
TimingStats measure_kernel(Fn&& fn, int width, int height, int warmup, int runs) {
    for (int w = 0; w < warmup; ++w) {
        fn();
    }

    std::vector<double> times_ms;
    times_ms.reserve(static_cast<std::size_t>(runs));

    for (int r = 0; r < runs; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        fn();
        const auto t1 = std::chrono::steady_clock::now();
        times_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }

    TimingStats stats;
    const double sum_ms = std::accumulate(times_ms.begin(), times_ms.end(), 0.0);
    stats.mean_ms = sum_ms / static_cast<double>(runs);
    stats.min_ms = times_ms.front();

    double sq_diff_sum = 0.0;
    for (const double t : times_ms) {
        if (t < stats.min_ms) stats.min_ms = t;
        const double d = t - stats.mean_ms;
        sq_diff_sum += d * d;
    }
    stats.std_ms = (runs > 1)
        ? std::sqrt(sq_diff_sum / static_cast<double>(runs - 1))
        : 0.0;

    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    stats.mpixels_per_sec = (pixels / (stats.mean_ms / 1000.0)) / 1e6;
    return stats;
}

SimdRow run_case(const sobel::ImageRGBA& input, sobel::ImageRGBA& simd_out,
                 const std::string& source, int warmup, int runs, bool skip_seq) {
    SimdRow row{};
    row.source = source;
    row.width = input.width;
    row.height = input.height;

    row.simd = measure_kernel(
        [&]() { sobel::sobel_simd_into(input, simd_out); },
        input.width, input.height, warmup, runs);
    row.checksum = fnv1a_checksum(simd_out);

    std::cout << std::left << std::setw(12) << (std::to_string(row.width) + "x" + std::to_string(row.height))
              << std::right << std::fixed << std::setprecision(3)
              << std::setw(12) << row.simd.mean_ms
              << std::setw(12) << row.simd.min_ms
              << std::setw(12) << row.simd.std_ms
              << std::setw(14) << row.simd.mpixels_per_sec;

    if (!skip_seq) {
        sobel::ImageRGBA seq_out(input.width, input.height);
        const TimingStats seq_stats = measure_kernel(
            [&]() { sobel::sobel_sequential_into(input, seq_out); },
            input.width, input.height, warmup, runs);

        const auto diff = sobel::compare_images(seq_out, simd_out);
        row.seq_ms = seq_stats.mean_ms;
        row.speedup = seq_stats.mean_ms / row.simd.mean_ms;
        row.exact_match = diff.exact_match();

        std::cout << std::setw(12) << row.seq_ms
                  << std::setw(10) << std::setprecision(2) << row.speedup << "x"
                  << std::setw(10) << (row.exact_match ? "EXACT" : "DIFF");
    }

    std::cout << "   0x" << std::hex << std::setw(16) << std::setfill('0') << row.checksum
              << std::dec << std::setfill(' ') << "\n";
    return row;
}

void write_simd_csv(const std::string& path, const std::vector<SimdRow>& rows, int warmup, int runs) {
    std::ofstream csv(path);
    if (!csv) {
        std::cerr << "[WARN] No se pudo escribir CSV en: " << path << "\n";
        return;
    }
    csv << "source,resolution,width,height,pixels,backend,warmup,runs,"
           "simd_mean_ms,simd_min_ms,simd_std_ms,throughput_mpx_s,"
           "seq_mean_ms,speedup_vs_seq,exact_match,checksum_fnv1a\n";
    for (const auto& r : rows) {
        const std::size_t px = static_cast<std::size_t>(r.width) * static_cast<std::size_t>(r.height);
        csv << r.source << "," << r.width << "x" << r.height << ","
            << r.width << "," << r.height << "," << px << ","
            << sobel::sobel_simd_backend() << "," << warmup << "," << runs << ","
            << std::fixed << std::setprecision(6)
            << r.simd.mean_ms << "," << r.simd.min_ms << "," << r.simd.std_ms << ","
            << r.simd.mpixels_per_sec << "," << r.seq_ms << "," << r.speedup << ","
            << (r.exact_match ? 1 : 0) << ",0x" << std::hex << std::setw(16) << std::setfill('0')
            << r.checksum << std::dec << "\n";
    }
    std::cout << "  -> CSV guardado   : " << path << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
        print_usage(argv[0]);
        return 1;
    }
    if (opts.show_help) {
        print_usage(argv[0]);
        return 0;
    }

    try {
        if (!opts.input_image.empty()) {
            const std::string in_path = sobel::resolve_input_image_path(opts.input_image);
            const std::string stem = sobel::image_stem(in_path);
            const sobel::ImageRGBA input = sobel::load_image(in_path);
            sobel::ImageRGBA output(input.width, input.height);

            if (!opts.no_clean) {
                sobel::clean_backend_outputs("simd");
            }

            std::cout << "=== Sobel RGBA32 SIMD (" << sobel::sobel_simd_backend() << " - Imagen Real) ===\n"
                      << "Entrada : " << in_path << " (" << input.width << "x" << input.height << ")\n"
                      << "Warmup  : " << opts.warmup << " | Runs: " << opts.runs << "\n\n";

            std::cout << std::left << std::setw(12) << "Resolucion"
                      << std::right << std::setw(12) << "SIMD (ms)" << std::setw(12) << "Min (ms)"
                      << std::setw(12) << "Std (ms)" << std::setw(14) << "Q (MPix/s)";
            if (!opts.skip_seq) {
                std::cout << std::setw(12) << "Seq (ms)" << std::setw(11) << "Speedup" << std::setw(10) << "Match";
            }
            std::cout << "   Checksum (FNV-1a)\n"
                      << std::string(opts.skip_seq ? 81 : 114, '-') << "\n";

            const SimdRow row = run_case(input, output, stem, opts.warmup, opts.runs, opts.skip_seq);

            const std::string out_png = sobel::make_output_image_path(stem, "simd");
            if (sobel::save_png(out_png, output)) {
                std::cout << "  -> Imagen guardada: " << out_png << "\n";
            } else {
                std::cerr << "[ERROR] No se pudo guardar " << out_png << "\n";
                return 1;
            }

            const std::string csv_path = opts.csv_path.empty()
                ? sobel::make_metrics_csv_path("simd", stem + "_simd.csv")
                : opts.csv_path;
            write_simd_csv(csv_path, {row}, opts.warmup, opts.runs);
            return row.exact_match ? 0 : 2;
        }

        std::vector<Resolution> targets;
        if (opts.width > 0 && opts.height > 0) {
            targets.push_back({opts.width, opts.height});
        } else {
            targets = {{512, 512}, {1920, 1080}, {3840, 2160}};
        }

        std::cout << "=== Sobel RGBA32 SIMD (" << sobel::sobel_simd_backend() << ") ===\n"
                  << "Warmup: " << opts.warmup << " | Runs: " << opts.runs << "\n\n";

        std::cout << std::left << std::setw(12) << "Resolucion"
                  << std::right << std::setw(12) << "SIMD (ms)" << std::setw(12) << "Min (ms)"
                  << std::setw(12) << "Std (ms)" << std::setw(14) << "Q (MPix/s)";
        if (!opts.skip_seq) {
            std::cout << std::setw(12) << "Seq (ms)" << std::setw(11) << "Speedup" << std::setw(10) << "Match";
        }
        std::cout << "   Checksum (FNV-1a)\n"
                  << std::string(opts.skip_seq ? 81 : 114, '-') << "\n";

        bool all_exact = true;
        std::vector<SimdRow> rows;
        for (const auto& res : targets) {
            const sobel::ImageRGBA input = sobel::make_deterministic_pattern(res.width, res.height, 42);
            sobel::ImageRGBA simd_out(res.width, res.height);
            const SimdRow row = run_case(input, simd_out, "synthetic", opts.warmup, opts.runs, opts.skip_seq);
            rows.push_back(row);
            if (!row.exact_match) all_exact = false;

            if (!opts.save_prefix.empty()) {
                const std::string tag = std::to_string(res.width) + "x" + std::to_string(res.height);
                const std::string in_png = opts.save_prefix + "_" + tag + "_input.png";
                const std::string out_png = opts.save_prefix + "_" + tag + "_simd_output.png";
                if (sobel::save_png(in_png, input) && sobel::save_png(out_png, simd_out)) {
                    std::cout << "  -> Guardado: " << in_png << " y " << out_png << "\n";
                }
            }
        }

        if (!opts.csv_path.empty()) {
            write_simd_csv(opts.csv_path, rows, opts.warmup, opts.runs);
        }

        return all_exact ? 0 : 2;
    } catch (const std::exception& ex) {
        std::cerr << "[ERROR] " << ex.what() << "\n";
        return 1;
    }
}
