#include "sobel_fpga.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace sobel {

namespace {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
void close_socket(SocketHandle s) {
    if (s != kInvalidSocket) {
        closesocket(s);
    }
}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
void close_socket(SocketHandle s) {
    if (s != kInvalidSocket) {
        close(s);
    }
}
#endif

constexpr char kHexDigits[] = "0123456789ABCDEF";

uint8_t hex_nibble(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
    throw std::runtime_error(std::string("Caracter hexadecimal invalido en respuesta JTAG: ") + c);
}

// Convierte una palabra little-endian de 16 bytes (`bytes[0]` = LSB, `bytes[15]` = MSB)
// a string hexadecimal de 32 caracteres MSB-first (formato exacto de `device_virtual_dr_shift -value_in_hex`).
std::string word128_to_hex(const uint8_t* bytes) {
    std::string hex(32, '0');
    for (int i = 0; i < 16; ++i) {
        const uint8_t b = bytes[15 - i];
        hex[static_cast<std::size_t>(i * 2 + 0)] = kHexDigits[(b >> 4) & 0x0F];
        hex[static_cast<std::size_t>(i * 2 + 1)] = kHexDigits[b & 0x0F];
    }
    return hex;
}

// Convierte string hex MSB-first de 32 caracteres a 16 bytes little-endian (`bytes[0]` = LSB).
void hex_to_word128(const std::string& hex, uint8_t* out_bytes) {
    if (hex.size() != 32) {
        throw std::runtime_error("Palabra hex JTAG con longitud inesperada: " + std::to_string(hex.size()));
    }
    for (int i = 0; i < 16; ++i) {
        const uint8_t hi = hex_nibble(hex[static_cast<std::size_t>(i * 2 + 0)]);
        const uint8_t lo = hex_nibble(hex[static_cast<std::size_t>(i * 2 + 1)]);
        out_bytes[15 - i] = static_cast<uint8_t>((hi << 4) | lo);
    }
}

std::string resolve_quartus_stp_path(const std::string& custom) {
    namespace fs = std::filesystem;
    if (!custom.empty() && fs::exists(custom)) {
        return custom;
    }
    if (const char* env_p = std::getenv("QUARTUS_STP")) {
        if (*env_p && fs::exists(env_p)) {
            return env_p;
        }
    }
    const char* candidates[] = {
        "C:\\intelFPGA_lite\\20.1\\quartus\\bin64\\quartus_stp.exe",
        "C:\\intelFPGA_lite\\21.1\\quartus\\bin64\\quartus_stp.exe",
        "C:\\intelFPGA_lite\\22.1std\\quartus\\bin64\\quartus_stp.exe",
        "C:\\intelFPGA_lite\\23.1std\\quartus\\bin64\\quartus_stp.exe",
        "C:\\intelFPGA_lite\\24.1std\\quartus\\bin64\\quartus_stp.exe",
        "C:\\altera\\20.1\\quartus\\bin64\\quartus_stp.exe",
    };
    for (const char* path : candidates) {
        if (fs::exists(path)) {
            return path;
        }
    }
    return "quartus_stp.exe";
}

std::string resolve_tcl_script_path(const std::string& custom) {
    namespace fs = std::filesystem;
    if (!custom.empty() && fs::exists(custom)) {
        return fs::absolute(custom).string();
    }
    const char* candidates[] = {
        "fpga/scripts/jtag_sobel_server.tcl",
        "proyecto_2/fpga/scripts/jtag_sobel_server.tcl",
        "../fpga/scripts/jtag_sobel_server.tcl",
    };
    for (const char* path : candidates) {
        if (fs::exists(path)) {
            return fs::absolute(path).string();
        }
    }
    throw std::runtime_error(
        "No se encontro 'fpga/scripts/jtag_sobel_server.tcl'. "
        "Ejecute desde proyecto_2/ o indique --tcl-script <ruta>.");
}

}  // namespace

struct SobelFpgaClient::Impl {
    FpgaConnectionOptions opts;
    SocketHandle sock = kInvalidSocket;
    bool wsa_initialized = false;
    bool launched_server = false;
    std::string rx_buffer;
    std::string device_desc;

#ifdef _WIN32
    PROCESS_INFORMATION proc_info{};
    bool has_proc = false;
#endif

    void init_network() {
#ifdef _WIN32
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            throw std::runtime_error("WSAStartup fallo al inicializar Winsock2.");
        }
        wsa_initialized = true;
#endif
    }

    bool try_connect() {
        SocketHandle s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == kInvalidSocket) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(opts.port));
        if (inet_pton(AF_INET, opts.host.c_str(), &addr.sin_addr) != 1) {
            close_socket(s);
            throw std::runtime_error("Direccion IP invalida: " + opts.host);
        }
        if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_socket(s);
            return false;
        }
        sock = s;
        return true;
    }

    void launch_tcl_server() {
#ifdef _WIN32
        const std::string stp_exe = resolve_quartus_stp_path(opts.quartus_stp_exe);
        const std::string tcl_path = resolve_tcl_script_path(opts.tcl_script_path);

        std::string cmdline = "\"" + stp_exe + "\" -t \"" + tcl_path +
                              "\" --port " + std::to_string(opts.port);

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        std::vector<char> cmd_buf(cmdline.begin(), cmdline.end());
        cmd_buf.push_back('\0');

        if (!CreateProcessA(
                nullptr, cmd_buf.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, nullptr, &si, &proc_info)) {
            throw std::runtime_error(
                "No se pudo iniciar quartus_stp.exe (" + stp_exe + "). "
                "Verifique la ruta o lance manualmente: " + cmdline);
        }
        has_proc = true;
        launched_server = true;
#else
        throw std::runtime_error(
            "Autostart solo soportado en Windows. Inicie jtag_sobel_server.tcl manualmente.");
#endif
    }

    void send_all(const std::string& data) {
        std::size_t sent = 0;
        while (sent < data.size()) {
            const int chunk = static_cast<int>(
                std::min<std::size_t>(data.size() - sent, 65536U));
            const int n = ::send(sock, data.data() + sent, chunk, 0);
            if (n <= 0) {
                throw std::runtime_error("Error enviando datos al servidor JTAG TCP.");
            }
            sent += static_cast<std::size_t>(n);
        }
    }

    std::string recv_line() {
        while (true) {
            const std::size_t nl = rx_buffer.find('\n');
            if (nl != std::string::npos) {
                std::string line = rx_buffer.substr(0, nl);
                rx_buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                return line;
            }
            char tmp[8192];
            const int n = ::recv(sock, tmp, sizeof(tmp), 0);
            if (n <= 0) {
                throw std::runtime_error(
                    "Conexion cerrada inesperadamente por el servidor JTAG Tcl.");
            }
            rx_buffer.append(tmp, static_cast<std::size_t>(n));
        }
    }

    void shutdown() noexcept {
        if (sock != kInvalidSocket) {
            if (launched_server) {
                try {
                    send_all("QUIT\n");
                    (void)recv_line();
                } catch (...) {
                }
            }
            close_socket(sock);
            sock = kInvalidSocket;
        }
#ifdef _WIN32
        if (has_proc) {
            WaitForSingleObject(proc_info.hProcess, 3000);
            CloseHandle(proc_info.hProcess);
            CloseHandle(proc_info.hThread);
            has_proc = false;
        }
        if (wsa_initialized) {
            WSACleanup();
            wsa_initialized = false;
        }
#endif
    }
};

SobelFpgaClient::SobelFpgaClient(const FpgaConnectionOptions& opts)
    : impl_(std::make_unique<Impl>()) {
    impl_->opts = opts;
    impl_->init_network();

    if (!impl_->try_connect()) {
        if (!opts.autostart) {
            impl_->shutdown();
            throw std::runtime_error(
                "No se pudo conectar al servidor JTAG en " + opts.host + ":" +
                std::to_string(opts.port) +
                ". Inicielo primero con quartus_stp.exe -t fpga/scripts/jtag_sobel_server.tcl.");
        }

        impl_->launch_tcl_server();
        bool connected = false;
        for (int attempt = 0; attempt < 80; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            if (impl_->try_connect()) {
                connected = true;
                break;
            }
        }
        if (!connected) {
            impl_->shutdown();
            throw std::runtime_error(
                "Timeout esperando arranque de jtag_sobel_server.tcl en puerto " +
                std::to_string(opts.port) +
                ". Verifique que la DE1-SoC este conectada y programada con output_files/top.sof.");
        }
    }

    impl_->device_desc = ping();
}

SobelFpgaClient::~SobelFpgaClient() {
    if (impl_) {
        impl_->shutdown();
    }
}

std::string SobelFpgaClient::ping() {
    impl_->send_all("PING\n");
    const std::string resp = impl_->recv_line();
    if (resp.rfind("PONG", 0) != 0) {
        throw std::runtime_error("Respuesta inesperada a PING: " + resp);
    }
    return resp.size() > 5 ? resp.substr(5) : "DE1-SoC";
}

void SobelFpgaClient::reset() {
    impl_->send_all("RESET\n");
    const std::string resp = impl_->recv_line();
    if (resp != "OK") {
        throw std::runtime_error("ISA_RESET fallo: " + resp);
    }
}

void SobelFpgaClient::query_status(uint32_t& status_reg, uint32_t& cycle_count) {
    impl_->send_all("STATUS\n");
    const std::string resp = impl_->recv_line();
    if (resp.rfind("OK ", 0) != 0) {
        throw std::runtime_error("ISA_STATUS fallo: " + resp);
    }
    std::istringstream iss(resp.substr(3));
    std::string st_hex;
    iss >> st_hex >> cycle_count;
    status_reg = static_cast<uint32_t>(std::stoul(st_hex, nullptr, 16));
}

FpgaTileResponse SobelFpgaClient::execute_tile(int tile_w, int tile_h,
                                               const std::vector<uint8_t>& packed_in) {
    const int wpr = (tile_w + FpgaArchConfig::kLanes - 1) / FpgaArchConfig::kLanes;
    const int num_words = wpr * tile_h;
    if (packed_in.size() != static_cast<std::size_t>(num_words) * 16U) {
        throw std::invalid_argument("Tamano de buffer packed_in no coincide con tile_w x tile_h.");
    }

    // Construir solicitud completa en memoria para enviarla en rafaga por TCP local
    std::string req;
    req.reserve(64U + static_cast<std::size_t>(num_words) * 33U);
    req += "TILE " + std::to_string(tile_w) + " " + std::to_string(tile_h) + " " +
           std::to_string(num_words) + "\n";

    for (int i = 0; i < num_words; ++i) {
        req += word128_to_hex(packed_in.data() + static_cast<std::size_t>(i) * 16U);
        req.push_back('\n');
    }

    impl_->send_all(req);

    const std::string header = impl_->recv_line();
    if (header.rfind("OK ", 0) != 0) {
        throw std::runtime_error("Error ejecutando tile en FPGA: " + header);
    }

    FpgaTileResponse res{};
    std::istringstream iss(header.substr(3));
    std::string st_hex;
    iss >> st_hex >> res.cycles >> res.h2d_ms >> res.d2h_ms;
    res.status_reg = static_cast<uint32_t>(std::stoul(st_hex, nullptr, 16));

    res.packed_out.resize(static_cast<std::size_t>(num_words) * 16U);
    for (int i = 0; i < num_words; ++i) {
        const std::string line = impl_->recv_line();
        hex_to_word128(line, res.packed_out.data() + static_cast<std::size_t>(i) * 16U);
    }
    return res;
}

double SobelFpgaClient::clock_mhz() const noexcept {
    return impl_->opts.clock_mhz;
}

const std::string& SobelFpgaClient::device_description() const noexcept {
    return impl_->device_desc;
}

// ============================================================================
// Motor de Tiling Horizontal con Halo de 1 fila (exactitud bit a bit 1x1..4K)
// ============================================================================
void sobel_fpga_into_with_executor(const ImageRGBA& input,
                                   ImageRGBA& output,
                                   const TileExecutorFn& executor,
                                   double clock_mhz,
                                   FpgaTimingResult* timing) {
    if (!input.is_valid()) {
        throw std::invalid_argument("Imagen de entrada invalida para sobel_fpga.");
    }
    if (output.width != input.width || output.height != input.height || !output.is_valid()) {
        throw std::invalid_argument("Dimensiones de salida no coinciden con la entrada.");
    }
    if (input.width > FpgaArchConfig::kMaxWidth) {
        throw std::invalid_argument("El ancho excede MAX_WIDTH de la FPGA (3840).");
    }

    const auto wall_t0 = std::chrono::steady_clock::now();

    const int W = input.width;
    const int H = input.height;
    const int wpr = (W + FpgaArchConfig::kLanes - 1) / FpgaArchConfig::kLanes;
    const int max_tile_h = FpgaArchConfig::kBramDepth / wpr;
    if (max_tile_h < 3 && H > max_tile_h) {
        throw std::runtime_error("BRAM insuficiente para tiling con halo en este ancho.");
    }

    FpgaTimingResult acc{};
    acc.clock_mhz = clock_mhz;

    std::vector<uint8_t> tile_in;
    int y_start = 0;

    while (y_start < H) {
        const bool has_top_halo = (y_start > 0);
        // Calcular cuantas filas utiles caben reservando halo superior e inferior si hacen falta
        int usable_h = 0;
        if (!has_top_halo && H <= max_tile_h) {
            // La imagen entera cabe en un unico tile sin dividir
            usable_h = H;
        } else {
            const int rem = H - y_start;
            const int max_without_bot = max_tile_h - (has_top_halo ? 1 : 0);
            if (rem <= max_without_bot) {
                usable_h = rem;  // Ultimo tile (sin halo inferior)
            } else {
                usable_h = max_tile_h - (has_top_halo ? 1 : 0) - 1;  // Reserva 1 fila halo inferior
            }
        }

        const int y_end = y_start + usable_h;
        const bool has_bot_halo = (y_end < H);
        const int src_y0 = has_top_halo ? (y_start - 1) : 0;
        const int src_y1 = has_bot_halo ? (y_end + 1) : H;
        const int tile_h = src_y1 - src_y0;

        // Empaquetar filas [src_y0 .. src_y1) en palabras de 128 bits (16 bytes = 4 pixeles)
        const std::size_t row_bytes_src = static_cast<std::size_t>(W) * 4U;
        const std::size_t row_bytes_pad = static_cast<std::size_t>(wpr) * 16U;
        tile_in.assign(static_cast<std::size_t>(tile_h) * row_bytes_pad, 0);

        for (int ty = 0; ty < tile_h; ++ty) {
            const uint8_t* src_row = input.data.data() +
                                     static_cast<std::size_t>(src_y0 + ty) * row_bytes_src;
            uint8_t* dst_row = tile_in.data() + static_cast<std::size_t>(ty) * row_bytes_pad;
            std::memcpy(dst_row, src_row, row_bytes_src);
        }

        // Ejecutar el tile en la FPGA (o backend mock)
        const FpgaTileResponse resp = executor(W, tile_h, tile_in);

        // Desempaquetar unicamente las filas utiles (descartando las filas de halo)
        const int out_row_offset = has_top_halo ? 1 : 0;
        for (int uy = 0; uy < usable_h; ++uy) {
            const uint8_t* src_row = resp.packed_out.data() +
                                     static_cast<std::size_t>(out_row_offset + uy) * row_bytes_pad;
            uint8_t* dst_row = output.data.data() +
                               static_cast<std::size_t>(y_start + uy) * row_bytes_src;
            std::memcpy(dst_row, src_row, row_bytes_src);
        }

        acc.total_cycles += static_cast<uint64_t>(resp.cycles);
        acc.h2d_ms += resp.h2d_ms;
        acc.d2h_ms += resp.d2h_ms;
        acc.tile_count += 1;

        y_start = y_end;
    }

    const auto wall_t1 = std::chrono::steady_clock::now();
    acc.total_ms = std::chrono::duration<double, std::milli>(wall_t1 - wall_t0).count();
    acc.compute_ms = static_cast<double>(acc.total_cycles) / (clock_mhz * 1000.0);

    if (timing) {
        *timing = acc;
    }
}

void sobel_fpga_into(SobelFpgaClient& client,
                     const ImageRGBA& input,
                     ImageRGBA& output,
                     FpgaTimingResult* timing) {
    TileExecutorFn exec = [&client](int tw, int th, const std::vector<uint8_t>& in) {
        return client.execute_tile(tw, th, in);
    };
    sobel_fpga_into_with_executor(input, output, exec, client.clock_mhz(), timing);
}

ImageRGBA sobel_fpga(SobelFpgaClient& client,
                     const ImageRGBA& input,
                     FpgaTimingResult* timing) {
    ImageRGBA output(input.width, input.height);
    sobel_fpga_into(client, input, output, timing);
    return output;
}

}  // namespace sobel
