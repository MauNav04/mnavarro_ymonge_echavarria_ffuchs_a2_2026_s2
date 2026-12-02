#include "image_rgba.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#endif

namespace sobel {

namespace {

void validate_dims(int width, int height) {
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("Image dimensions must be positive");
    }
}

void set_pixel(ImageRGBA& img, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    const std::size_t off = img.pixel_offset(x, y);
    img.data[off + 0] = r;
    img.data[off + 1] = g;
    img.data[off + 2] = b;
    img.data[off + 3] = a;
}

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

ImageRGBA load_ppm_p6(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("No se pudo abrir archivo PPM: " + path);
    }

    auto read_token = [&]() -> std::string {
        std::string tok;
        while (in) {
            int c = in.peek();
            if (c == EOF) break;
            if (std::isspace(c)) {
                in.get();
                continue;
            }
            if (c == '#') {
                std::string dummy;
                std::getline(in, dummy);
                continue;
            }
            in >> tok;
            break;
        }
        return tok;
    };

    const std::string magic = read_token();
    if (magic != "P6") {
        throw std::runtime_error("Formato PPM no soportado (se requiere P6 binario): " + path);
    }
    const int width = std::stoi(read_token());
    const int height = std::stoi(read_token());
    const int maxval = std::stoi(read_token());
    if (width <= 0 || height <= 0 || maxval != 255) {
        throw std::runtime_error("Encabezado PPM invalido en: " + path);
    }
    in.get();  // Consumir un unico byte separador tras maxval

    std::vector<uint8_t> rgb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U);
    in.read(reinterpret_cast<char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    if (!in) {
        throw std::runtime_error("Datos PPM incompletos en: " + path);
    }

    ImageRGBA img(width, height);
    const std::size_t count = img.pixel_count();
    for (std::size_t i = 0; i < count; ++i) {
        img.data[i * 4U + 0U] = rgb[i * 3U + 0U];
        img.data[i * 4U + 1U] = rgb[i * 3U + 1U];
        img.data[i * 4U + 2U] = rgb[i * 3U + 2U];
        img.data[i * 4U + 3U] = 255;
    }
    return img;
}

#ifndef _WIN32
ImageRGBA load_bmp_uncompressed(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("No se pudo abrir archivo BMP: " + path);
    }
    uint8_t hdr[54]{};
    in.read(reinterpret_cast<char*>(hdr), 54);
    if (!in || hdr[0] != 'B' || hdr[1] != 'M') {
        throw std::runtime_error("Archivo BMP invalido: " + path);
    }

    auto u32 = [&](std::size_t off) -> uint32_t {
        return static_cast<uint32_t>(hdr[off]) |
               (static_cast<uint32_t>(hdr[off + 1]) << 8) |
               (static_cast<uint32_t>(hdr[off + 2]) << 16) |
               (static_cast<uint32_t>(hdr[off + 3]) << 24);
    };
    auto i32 = [&](std::size_t off) -> int32_t {
        return static_cast<int32_t>(u32(off));
    };
    auto u16 = [&](std::size_t off) -> uint16_t {
        return static_cast<uint16_t>(hdr[off]) |
               static_cast<uint16_t>(static_cast<uint16_t>(hdr[off + 1]) << 8);
    };

    const uint32_t data_offset = u32(10);
    const int32_t raw_w = i32(18);
    const int32_t raw_h = i32(22);
    const uint16_t bpp = u16(28);
    const uint32_t compression = u32(30);

    if (raw_w <= 0 || raw_h == 0 || (bpp != 24 && bpp != 32) || compression != 0) {
        throw std::runtime_error("Solo se soportan BMP sin comprimir de 24 o 32 bits: " + path);
    }

    const int width = raw_w;
    const int height = std::abs(raw_h);
    const bool top_down = (raw_h < 0);
    const std::size_t bytes_per_px = static_cast<std::size_t>(bpp / 8);
    const std::size_t stride = ((static_cast<std::size_t>(width) * bytes_per_px) + 3U) & ~3U;

    in.seekg(static_cast<std::streamoff>(data_offset), std::ios::beg);
    std::vector<uint8_t> row(stride);
    ImageRGBA img(width, height);

    for (int r = 0; r < height; ++r) {
        in.read(reinterpret_cast<char*>(row.data()), static_cast<std::streamsize>(stride));
        if (!in) {
            throw std::runtime_error("Datos BMP incompletos en: " + path);
        }
        const int y = top_down ? r : (height - 1 - r);
        for (int x = 0; x < width; ++x) {
            const std::size_t src = static_cast<std::size_t>(x) * bytes_per_px;
            const uint8_t b = row[src + 0];
            const uint8_t g = row[src + 1];
            const uint8_t rv = row[src + 2];
            const uint8_t a = (bytes_per_px == 4U) ? row[src + 3] : 255;
            set_pixel(img, x, y, rv, g, b, a);
        }
    }
    return img;
}
#endif

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (len <= 0) {
        return std::wstring(utf8.begin(), utf8.end());
    }
    std::wstring wide(static_cast<std::size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), len);
    return wide;
}

struct ComInitGuard {
    bool should_uninit = false;
    ComInitGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr)) {
            should_uninit = true;
        }
    }
    ~ComInitGuard() {
        if (should_uninit) {
            CoUninitialize();
        }
    }
};

ImageRGBA load_image_wic(const std::string& path) {
    ComInitGuard com;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;

    auto release_all = [&]() {
        if (converter) converter->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
        if (factory) factory->Release();
    };

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        release_all();
        throw std::runtime_error("No se pudo inicializar WIC Imaging Factory en Windows.");
    }

    const std::wstring wpath = utf8_to_wide(path);
    hr = factory->CreateDecoderFromFilename(
        wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || !decoder) {
        release_all();
        throw std::runtime_error("WIC no pudo decodificar la imagen: " + path);
    }

    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        release_all();
        throw std::runtime_error("WIC no pudo obtener el frame 0 de: " + path);
    }

    UINT w = 0;
    UINT h = 0;
    hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) {
        release_all();
        throw std::runtime_error("Dimensiones invalidas reportadas por WIC para: " + path);
    }

    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr) || !converter) {
        release_all();
        throw std::runtime_error("WIC no pudo crear el conversor a RGBA32.");
    }

    hr = converter->Initialize(
        frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
        nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        release_all();
        throw std::runtime_error("WIC no pudo convertir a formato RGBA32: " + path);
    }

    ImageRGBA img(static_cast<int>(w), static_cast<int>(h));
    const UINT stride = w * 4U;
    hr = converter->CopyPixels(
        nullptr, stride, static_cast<UINT>(img.data.size()), img.data.data());
    release_all();
    if (FAILED(hr)) {
        throw std::runtime_error("WIC fallo al copiar pixeles de: " + path);
    }
    return img;
}

bool save_png_wic(const std::string& path, const ImageRGBA& img) {
    ComInitGuard com;
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    auto release_all = [&]() {
        if (props) props->Release();
        if (frame) frame->Release();
        if (encoder) encoder->Release();
        if (stream) stream->Release();
        if (factory) factory->Release();
    };

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) { release_all(); return false; }

    hr = factory->CreateStream(&stream);
    if (FAILED(hr) || !stream) { release_all(); return false; }

    const std::wstring wpath = utf8_to_wide(path);
    hr = stream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) { release_all(); return false; }

    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr) || !encoder) { release_all(); return false; }

    hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (FAILED(hr)) { release_all(); return false; }

    hr = encoder->CreateNewFrame(&frame, &props);
    if (FAILED(hr) || !frame) { release_all(); return false; }

    hr = frame->Initialize(props);
    if (FAILED(hr)) { release_all(); return false; }

    const UINT w = static_cast<UINT>(img.width);
    const UINT h = static_cast<UINT>(img.height);
    hr = frame->SetSize(w, h);
    if (FAILED(hr)) { release_all(); return false; }

    // WIC PNG espera BGRA32 (32bppBGRA) de forma nativa en Windows
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&fmt);
    if (FAILED(hr) || !IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        release_all();
        return false;
    }

    std::vector<uint8_t> bgra(img.data.size());
    const std::size_t count = img.pixel_count();
    for (std::size_t i = 0; i < count; ++i) {
        bgra[i * 4U + 0U] = img.data[i * 4U + 2U];  // B
        bgra[i * 4U + 1U] = img.data[i * 4U + 1U];  // G
        bgra[i * 4U + 2U] = img.data[i * 4U + 0U];  // R
        bgra[i * 4U + 3U] = img.data[i * 4U + 3U];  // A
    }

    hr = frame->WritePixels(h, w * 4U, static_cast<UINT>(bgra.size()), bgra.data());
    if (FAILED(hr)) { release_all(); return false; }

    hr = frame->Commit();
    if (FAILED(hr)) { release_all(); return false; }

    hr = encoder->Commit();
    release_all();
    return SUCCEEDED(hr);
}
#endif

}  // namespace

DiffMetrics compare_images(const ImageRGBA& expected, const ImageRGBA& actual) {
    if (!expected.is_valid() || !actual.is_valid()) {
        throw std::invalid_argument("Cannot compare invalid images");
    }
    if (expected.width != actual.width || expected.height != actual.height) {
        throw std::invalid_argument("Image dimensions do not match for comparison");
    }

    DiffMetrics metrics{};
    uint64_t abs_sum = 0;
    const std::size_t total_bytes = expected.byte_size();

    for (std::size_t i = 0; i < total_bytes; ++i) {
        const int diff = std::abs(static_cast<int>(expected.data[i]) - static_cast<int>(actual.data[i]));
        const uint8_t udiff = static_cast<uint8_t>(diff);
        if (udiff > metrics.max_abs_diff) {
            metrics.max_abs_diff = udiff;
        }
        if (diff != 0) {
            ++metrics.mismatch_count;
        }
        abs_sum += static_cast<uint64_t>(diff);
    }

    metrics.mae = static_cast<double>(abs_sum) / static_cast<double>(total_bytes);
    return metrics;
}

ImageRGBA make_constant_image(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    validate_dims(width, height);
    ImageRGBA img(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            set_pixel(img, x, y, r, g, b, a);
        }
    }
    return img;
}

ImageRGBA make_vertical_edge_image(int width, int height) {
    validate_dims(width, height);
    ImageRGBA img(width, height);
    const int split = width / 2;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint8_t v = (x < split) ? 0 : 255;
            set_pixel(img, x, y, v, v, v, 255);
        }
    }
    return img;
}

ImageRGBA make_horizontal_edge_image(int width, int height) {
    validate_dims(width, height);
    ImageRGBA img(width, height);
    const int split = height / 2;
    for (int y = 0; y < height; ++y) {
        const uint8_t v = (y < split) ? 0 : 255;
        for (int x = 0; x < width; ++x) {
            set_pixel(img, x, y, v, v, v, 255);
        }
    }
    return img;
}

ImageRGBA make_impulse_image(int width, int height, int ix, int iy, uint8_t r, uint8_t g, uint8_t b) {
    validate_dims(width, height);
    if (ix < 0 || ix >= width || iy < 0 || iy >= height) {
        throw std::out_of_range("Impulse coordinates out of image bounds");
    }
    ImageRGBA img = make_constant_image(width, height, 0, 0, 0, 255);
    set_pixel(img, ix, iy, r, g, b, 255);
    return img;
}

ImageRGBA make_isolated_channel_image(int width, int height, int channel, uint8_t value) {
    validate_dims(width, height);
    if (channel < 0 || channel > 2) {
        throw std::invalid_argument("Channel must be 0 (R), 1 (G), or 2 (B)");
    }
    ImageRGBA img = make_constant_image(width, height, 0, 0, 0, 255);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (x >= width / 2) {
                img.at(x, y, channel) = value;
            }
        }
    }
    return img;
}

ImageRGBA make_deterministic_pattern(int width, int height, uint32_t seed) {
    validate_dims(width, height);
    ImageRGBA img(width, height);
    uint32_t state = seed ? seed : 1U;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const uint8_t r = static_cast<uint8_t>(state & 0xFFU);
            const uint8_t g = static_cast<uint8_t>((state >> 8) & 0xFFU);
            const uint8_t b = static_cast<uint8_t>((state >> 16) & 0xFFU);
            set_pixel(img, x, y, r, g, b, 255);
        }
    }
    return img;
}

ImageRGBA load_image(const std::string& path) {
    namespace fs = std::filesystem;
    if (!fs::exists(path)) {
        throw std::runtime_error("Imagen de entrada no encontrada: " + path);
    }
    const std::string ext = to_lower_ascii(fs::path(path).extension().string());
    if (ext == ".ppm") {
        return load_ppm_p6(path);
    }
#ifdef _WIN32
    return load_image_wic(path);
#else
    if (ext == ".bmp") {
        return load_bmp_uncompressed(path);
    }
    throw std::runtime_error(
        "Formato '" + ext + "' no soportado en esta plataforma (use .ppm o .bmp en Linux; "
        "en Windows se soportan .jpg/.png/.bmp/.tif nativamente via WIC).");
#endif
}

std::string resolve_input_image_path(const std::string& input_arg) {
    namespace fs = std::filesystem;
    if (input_arg.empty()) {
        throw std::invalid_argument("Debe indicar el nombre o ruta de la imagen con --input.");
    }

    const fs::path direct(input_arg);
    if (fs::exists(direct) && fs::is_regular_file(direct)) {
        return direct.string();
    }

    const fs::path candidates[] = {
        fs::path("images") / "input" / input_arg,
        fs::path("proyecto_2") / "images" / "input" / input_arg,
        fs::path("..") / "images" / "input" / input_arg,
    };
    for (const auto& cand : candidates) {
        if (fs::exists(cand) && fs::is_regular_file(cand)) {
            return cand.string();
        }
    }

    // Si se paso solo el nombre sin extension (ej. "gtr_HQ"), buscar extensiones comunes
    if (!fs::path(input_arg).has_extension()) {
        const char* exts[] = {".jpg", ".jpeg", ".png", ".bmp", ".ppm", ".tif", ".tiff"};
        const fs::path dirs[] = {
            fs::path("images") / "input",
            fs::path("proyecto_2") / "images" / "input",
            fs::path("..") / "images" / "input",
        };
        for (const auto& dir : dirs) {
            for (const char* ext : exts) {
                const fs::path cand = dir / (input_arg + ext);
                if (fs::exists(cand) && fs::is_regular_file(cand)) {
                    return cand.string();
                }
            }
        }
    }

    std::ostringstream oss;
    oss << "No se encontro la imagen '" << input_arg
        << "' ni en la ruta directa ni en 'images/input/'.";
    const fs::path input_dir = fs::path("images") / "input";
    if (fs::exists(input_dir) && fs::is_directory(input_dir)) {
        oss << " Archivos disponibles en images/input/:";
        for (const auto& entry : fs::directory_iterator(input_dir)) {
            if (entry.is_regular_file()) {
                oss << " " << entry.path().filename().string();
            }
        }
    }
    throw std::runtime_error(oss.str());
}

std::string image_stem(const std::string& path) {
    return std::filesystem::path(path).stem().string();
}

void clean_backend_outputs(const std::string& backend_tag) {
    namespace fs = std::filesystem;
    const std::string tag_lower = to_lower_ascii(backend_tag);

    // 1. Limpiar imagenes previas de este backend en `images/output/`
    const fs::path out_dir = fs::path("images") / "output";
    fs::create_directories(out_dir);
    const std::string suffix_exact = "_" + tag_lower + ".png";
    const std::string marker_mid   = "_" + tag_lower + "_";
    for (const auto& entry : fs::directory_iterator(out_dir)) {
        if (!entry.is_regular_file()) continue;
        const std::string fname = to_lower_ascii(entry.path().filename().string());
        const bool ends_with_exact = (fname.size() >= suffix_exact.size() &&
                                      fname.compare(fname.size() - suffix_exact.size(),
                                                    suffix_exact.size(), suffix_exact) == 0);
        const bool has_mid_png = (fname.find(marker_mid) != std::string::npos &&
                                  fname.size() >= 4 &&
                                  fname.compare(fname.size() - 4, 4, ".png") == 0);
        if (ends_with_exact || has_mid_png) {
            std::error_code ec;
            fs::remove(entry.path(), ec);
        }
    }

    // 2. Limpiar CSVs previos de este backend en `metricas/<backend>/`
    const fs::path metrics_dir = fs::path("metricas") / tag_lower;
    fs::create_directories(metrics_dir);
    for (const auto& entry : fs::directory_iterator(metrics_dir)) {
        if (!entry.is_regular_file()) continue;
        if (to_lower_ascii(entry.path().extension().string()) == ".csv") {
            std::error_code ec;
            fs::remove(entry.path(), ec);
        }
    }
}

std::string make_output_image_path(const std::string& stem, const std::string& backend_tag) {
    namespace fs = std::filesystem;
    const fs::path out_dir = fs::path("images") / "output";
    fs::create_directories(out_dir);
    return (out_dir / (stem + "_" + to_lower_ascii(backend_tag) + ".png")).string();
}

std::string make_metrics_csv_path(const std::string& backend_tag, const std::string& filename) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path("metricas") / to_lower_ascii(backend_tag);
    fs::create_directories(dir);
    return (dir / filename).string();
}

bool save_ppm(const std::string& path, const ImageRGBA& img) {
    if (!img.is_valid()) {
        return false;
    }
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent);
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out << "P6\n" << img.width << " " << img.height << "\n255\n";
    std::vector<uint8_t> rgb_row(static_cast<std::size_t>(img.width) * 3U);
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            const std::size_t src = img.pixel_offset(x, y);
            const std::size_t dst = static_cast<std::size_t>(x) * 3U;
            rgb_row[dst + 0] = img.data[src + 0];
            rgb_row[dst + 1] = img.data[src + 1];
            rgb_row[dst + 2] = img.data[src + 2];
        }
        out.write(reinterpret_cast<const char*>(rgb_row.data()),
                  static_cast<std::streamsize>(rgb_row.size()));
    }
    return static_cast<bool>(out);
}

namespace {

uint32_t crc32_update(uint32_t crc, const uint8_t* data, std::size_t len) {
    crc = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

uint32_t adler32_compute(const uint8_t* data, std::size_t len) {
    uint32_t s1 = 1;
    uint32_t s2 = 0;
    constexpr uint32_t kMod = 65521U;
    for (std::size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % kMod;
        s2 = (s2 + s1) % kMod;
    }
    return (s2 << 16) | s1;
}

void write_be32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFU));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFU));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFU));
    buf.push_back(static_cast<uint8_t>(v & 0xFFU));
}

void append_png_chunk(std::vector<uint8_t>& png, const char type[4],
                      const uint8_t* payload, std::size_t len) {
    write_be32(png, static_cast<uint32_t>(len));
    const std::size_t type_pos = png.size();
    png.insert(png.end(), type, type + 4);
    if (len > 0) {
        png.insert(png.end(), payload, payload + len);
    }
    const uint32_t crc = crc32_update(0, png.data() + type_pos, 4 + len);
    write_be32(png, crc);
}

}  // namespace

bool save_png(const std::string& path, const ImageRGBA& img) {
    if (!img.is_valid()) {
        return false;
    }
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent);
    }

#ifdef _WIN32
    if (save_png_wic(path, img)) {
        return true;
    }
#endif

    const std::size_t row_bytes = static_cast<std::size_t>(img.width) * 4U;
    const std::size_t raw_size = static_cast<std::size_t>(img.height) * (1U + row_bytes);
    std::vector<uint8_t> raw(raw_size);

    for (int y = 0; y < img.height; ++y) {
        const std::size_t dst_row = static_cast<std::size_t>(y) * (1U + row_bytes);
        raw[dst_row] = 0;  // Filter type 0 (None)
        const std::size_t src_row = static_cast<std::size_t>(y) * row_bytes;
        std::copy(img.data.begin() + static_cast<std::ptrdiff_t>(src_row),
                  img.data.begin() + static_cast<std::ptrdiff_t>(src_row + row_bytes),
                  raw.begin() + static_cast<std::ptrdiff_t>(dst_row + 1U));
    }

    // Stream zlib con bloques DEFLATE sin comprimir (BTYPE=00).
    std::vector<uint8_t> zlib_stream;
    zlib_stream.reserve(raw_size + (raw_size / 65535U + 1U) * 5U + 6U);
    zlib_stream.push_back(0x78);
    zlib_stream.push_back(0x01);

    std::size_t offset = 0;
    while (offset < raw_size) {
        const std::size_t chunk = std::min<std::size_t>(65535U, raw_size - offset);
        const bool is_last = (offset + chunk) == raw_size;
        zlib_stream.push_back(is_last ? 0x01 : 0x00);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib_stream.push_back(static_cast<uint8_t>(len16 & 0xFFU));
        zlib_stream.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFFU));
        zlib_stream.push_back(static_cast<uint8_t>(nlen16 & 0xFFU));
        zlib_stream.push_back(static_cast<uint8_t>((nlen16 >> 8) & 0xFFU));
        zlib_stream.insert(zlib_stream.end(),
                           raw.begin() + static_cast<std::ptrdiff_t>(offset),
                           raw.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
        offset += chunk;
    }
    write_be32(zlib_stream, adler32_compute(raw.data(), raw.size()));

    std::vector<uint8_t> png;
    static constexpr uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    write_be32(ihdr, static_cast<uint32_t>(img.width));
    write_be32(ihdr, static_cast<uint32_t>(img.height));
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(6);  // color type: RGBA
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_png_chunk(png, "IDAT", zlib_stream.data(), zlib_stream.size());
    append_png_chunk(png, "IEND", nullptr, 0);

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(png.data()),
              static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(out);
}

}  // namespace sobel
