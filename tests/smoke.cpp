#include "miraOCR.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::array<std::string_view, 10> kLeftL = {
    "0001101", "0011001", "0010011", "0111101", "0100011",
    "0110001", "0101111", "0111011", "0110111", "0001011"
};
constexpr std::array<std::string_view, 10> kLeftG = {
    "0100111", "0110011", "0011011", "0100001", "0011101",
    "0111001", "0000101", "0010001", "0001001", "0010111"
};
constexpr std::array<std::string_view, 10> kRight = {
    "1110010", "1100110", "1101100", "1000010", "1011100",
    "1001110", "1010000", "1000100", "1001000", "1110100"
};
constexpr std::array<std::string_view, 10> kParity = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int digit(char c) {
    require(c >= '0' && c <= '9', "EAN non numerico nel test");
    return c - '0';
}

std::string make_ean13(std::string first_twelve) {
    require(first_twelve.size() == 12, "Il payload EAN-13 deve avere 12 cifre");
    int sum = 0;
    for (std::size_t i = 0; i < first_twelve.size(); ++i)
        sum += digit(first_twelve[i]) * (i % 2 == 0 ? 1 : 3);
    first_twelve.push_back(static_cast<char>('0' + (10 - sum % 10) % 10));
    return first_twelve;
}

std::vector<std::uint8_t> raster_ean13(const std::string& value, int& width, int& height,
                                       int module_pixels = 4, int bar_height = 96) {
    require(value.size() == 13, "EAN-13 incompleto nel test");
    std::string bits = "101";
    const auto parity = kParity[static_cast<std::size_t>(digit(value[0]))];
    for (int i = 0; i < 6; ++i) {
        const auto index = static_cast<std::size_t>(digit(value[static_cast<std::size_t>(i + 1)]));
        bits += parity[static_cast<std::size_t>(i)] == 'L' ? kLeftL[index] : kLeftG[index];
    }
    bits += "01010";
    for (int i = 7; i < 13; ++i)
        bits += kRight[static_cast<std::size_t>(digit(value[static_cast<std::size_t>(i)]))];
    bits += "101";
    require(bits.size() == 95, "Geometria EAN-13 errata nel test");

    constexpr int quiet_modules = 14;
    height = bar_height;
    width = static_cast<int>(bits.size() + 2 * quiet_modules) * module_pixels;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width * height), 255);
    for (std::size_t module = 0; module < bits.size(); ++module) {
        if (bits[module] != '1') continue;
        const int x0 = (quiet_modules + static_cast<int>(module)) * module_pixels;
        for (int y = 0; y < height; ++y)
            for (int dx = 0; dx < module_pixels; ++dx)
                pixels[static_cast<std::size_t>(y * width + x0 + dx)] = 0;
    }
    return pixels;
}

// QR Model 2, versione 1, correzione M, testo "OCRCPP-QR-TEST".
// Matrice statica di test: nessuna dipendenza per build ed esecuzione.
std::vector<std::uint8_t> raster_qr(int& width, int& height, int module_pixels = 8) {
    constexpr std::array<std::string_view, 21> rows = {
        "111111101100001111111",
        "100000101101101000001",
        "101110101111001011101",
        "101110100111001011101",
        "101110101110101011101",
        "100000100011101000001",
        "111111101010101111111",
        "000000000001100000000",
        "100111111110110010111",
        "010100001110111000001",
        "001110100110001110111",
        "001010011101011011000",
        "001111101100000100101",
        "000000001111101011111",
        "111111101100110001000",
        "100000101011101010110",
        "101110101011100010111",
        "101110101011110100000",
        "101110100110011010011",
        "100000100000011010010",
        "111111101101010101010"
    };
    constexpr int quiet_modules = 4;
    width = height = (21 + 2 * quiet_modules) * module_pixels;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width * height), 255);
    for (int row = 0; row < 21; ++row) {
        require(rows[static_cast<std::size_t>(row)].size() == 21, "Fixture QR errata");
        for (int col = 0; col < 21; ++col) {
            if (rows[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] != '1') continue;
            const int x0 = (col + quiet_modules) * module_pixels;
            const int y0 = (row + quiet_modules) * module_pixels;
            for (int dy = 0; dy < module_pixels; ++dy)
                for (int dx = 0; dx < module_pixels; ++dx)
                    pixels[static_cast<std::size_t>((y0 + dy) * width + x0 + dx)] = 0;
        }
    }
    return pixels;
}

const miraOCR::Code* find_code(const std::vector<miraOCR::Code>& codes,
                             std::string_view format, std::string_view text) {
    const auto it = std::find_if(codes.begin(), codes.end(), [&](const miraOCR::Code& code) {
        return code.format == format && code.text == text;
    });
    return it == codes.end() ? nullptr : &*it;
}

void check_box(const miraOCR::Box& box) {
    require(box.w > 0.0 && box.h > 0.0, "Rettangolo EAN vuoto");
    require(box.x >= 0.0 && box.y >= 0.0 && box.x + box.w <= 1.001 &&
            box.y + box.h <= 1.001, "Rettangolo EAN fuori dal frame");
}

} // namespace

int main() {
    try {
        const std::string ean = make_ean13("590123412345");
        int width = 0;
        int height = 0;
        const auto pixels = raster_ean13(ean, width, height);
        const miraOCR::Frame frame{pixels.data(), width, height, width, miraOCR::PixelFormat::Gray8};
        miraOCR::Scanner scanner;

        miraOCR::ScanOptions native_options;
        native_options.mode = miraOCR::Mode::Single;
        native_options.engine = miraOCR::Engine::NativeEan;
        const auto native_codes = scanner.scan(frame, native_options);
        const auto* native_ean = find_code(native_codes, "ean_13", ean);
        require(native_ean != nullptr, "Il motore nativo non ha letto l'EAN-13 valido");
        check_box(native_ean->box);

        miraOCR::ScanOptions multi_options;
        multi_options.mode = miraOCR::Mode::Single;
        multi_options.engine = miraOCR::Engine::MultiFormat;
        multi_options.formats = {"ean_13"};
        const auto multi_codes = scanner.scan(frame, multi_options);
        const auto* multi_ean = find_code(multi_codes, "ean_13", ean);
        require(multi_ean != nullptr, "Il motore multi formato non ha letto l'EAN-13 valido");
        check_box(multi_ean->box);

        int qr_width = 0;
        int qr_height = 0;
        const auto qr_pixels = raster_qr(qr_width, qr_height);
        const miraOCR::Frame qr_frame{qr_pixels.data(), qr_width, qr_height, qr_width,
                                    miraOCR::PixelFormat::Gray8};
        multi_options.formats = {"qr_code"};
        const auto qr_codes = scanner.scan(qr_frame, multi_options);
        const auto* qr = find_code(qr_codes, "qr_code", "OCRCPP-QR-TEST");
        require(qr != nullptr, "Il motore multi formato non ha letto il QR valido");
        check_box(qr->box);

        int small_qr_width = 0, small_qr_height = 0;
        const auto small_qr = raster_qr(small_qr_width, small_qr_height, 4);
        const miraOCR::Frame small_qr_frame{small_qr.data(), small_qr_width, small_qr_height,
                                           small_qr_width, miraOCR::PixelFormat::Gray8};
        multi_options.mode = miraOCR::Mode::AugmentedReality;
        const auto pure_qr_multi = scanner.scan(small_qr_frame, multi_options);
        require(find_code(pure_qr_multi, "qr_code", "OCRCPP-QR-TEST") != nullptr &&
                pure_qr_multi.size() == 1,
                "ROI QR pura in modo multiplo non letta");

        const std::string ean8 = "48512343";
        std::string ean8_bits = "101";
        for (int i = 0; i < 4; ++i)
            ean8_bits += kLeftL[static_cast<std::size_t>(digit(ean8[static_cast<std::size_t>(i)]))];
        ean8_bits += "01010";
        for (int i = 4; i < 8; ++i)
            ean8_bits += kRight[static_cast<std::size_t>(digit(ean8[static_cast<std::size_t>(i)]))];
        ean8_bits += "101";
        std::vector<std::uint8_t> qr_and_ean8(320u * 160u, 255);
        for (int y = 0; y < small_qr_height; ++y)
            std::copy_n(small_qr.data() + static_cast<std::size_t>(y) * small_qr_width,
                        small_qr_width, qr_and_ean8.data() + static_cast<std::size_t>(y + 12) * 320 + 8);
        for (std::size_t bit = 0; bit < ean8_bits.size(); ++bit) if (ean8_bits[bit] == '1')
            for (int y = 40; y < 100; ++y)
                for (int dx = 0; dx < 2; ++dx)
                    qr_and_ean8[static_cast<std::size_t>(y) * 320 + 160 + bit * 2 + dx] = 0;
        const miraOCR::Frame qr_and_ean8_frame{qr_and_ean8.data(), 320, 160, 320,
                                               miraOCR::PixelFormat::Gray8};
        multi_options.formats.clear();
        const auto mixed_roi_codes = scanner.scan(qr_and_ean8_frame, multi_options);
        require(find_code(mixed_roi_codes, "qr_code", "OCRCPP-QR-TEST") != nullptr &&
                find_code(mixed_roi_codes, "ean_8", ean8) != nullptr,
                "Fast path QR multi ha perso EAN-8 fuori riquadro");

        const int combined_width = width + qr_width + 64;
        const int combined_height = std::max(height, qr_height) + 32;
        std::vector<std::uint8_t> combined(static_cast<std::size_t>(combined_width) * combined_height, 255);
        for (int y = 0; y < height; ++y)
            std::copy_n(pixels.data() + static_cast<std::size_t>(y) * width, width,
                        combined.data() + static_cast<std::size_t>(y + 60) * combined_width + 8);
        for (int y = 0; y < qr_height; ++y)
            std::copy_n(qr_pixels.data() + static_cast<std::size_t>(y) * qr_width, qr_width,
                        combined.data() + static_cast<std::size_t>(y + 8) * combined_width + width + 32);
        const miraOCR::Frame combined_frame{combined.data(), combined_width, combined_height,
                                           combined_width, miraOCR::PixelFormat::Gray8};
        multi_options.mode = miraOCR::Mode::AugmentedReality;
        multi_options.formats.clear();
        const auto combined_codes = scanner.scan(combined_frame, multi_options);
        require(find_code(combined_codes, "ean_13", ean) != nullptr &&
                find_code(combined_codes, "qr_code", "OCRCPP-QR-TEST") != nullptr,
                "Il frame misto non restituisce EAN e QR insieme");
        auto photo_options = multi_options;
        photo_options.thorough_photo = true;
        const auto photo_codes = scanner.scan(combined_frame, photo_options);
        require(find_code(photo_codes, "ean_13", ean) != nullptr &&
                find_code(photo_codes, "qr_code", "OCRCPP-QR-TEST") != nullptr,
                "Opzione foto ha perso codici nel frame misto");

        int thin_width = 0, thin_height = 0;
        const auto thin_ean = raster_ean13(ean, thin_width, thin_height, 2, 3);
        std::vector<std::uint8_t> tall_canvas(480u * 1440u, 255);
        for (int y = 0; y < thin_height; ++y)
            std::copy_n(thin_ean.data() + static_cast<std::size_t>(y) * thin_width,
                        thin_width, tall_canvas.data() + static_cast<std::size_t>(287 + y) * 480 + 40);
        const miraOCR::Frame off_grid_ean{tall_canvas.data(),480,1440,480,
                                         miraOCR::PixelFormat::Gray8};
        miraOCR::ScanOptions ean_only;
        ean_only.mode = miraOCR::Mode::AugmentedReality;
        ean_only.formats = {"ean_13"};
        require(scanner.scan(off_grid_ean,ean_only).empty(),
                "Fixture EAN fuori scanline rapida non valida");
        ean_only.thorough_photo = true;
        require(find_code(scanner.scan(off_grid_ean,ean_only),"ean_13",ean) != nullptr,
                "Opzione foto non legge EAN fuori dalle scanline rapide");

        auto filtered_canvas = tall_canvas;
        const std::array<std::string_view,5> code128_patterns = {
            "211214", "111323", "131123", "411131", "2331112"
        }; // Start B, A, B, checksum, stop
        std::string code128_bits;
        for (const auto pattern : code128_patterns)
            for (std::size_t i=0;i<pattern.size();++i)
                code128_bits.append(static_cast<std::size_t>(pattern[i]-'0'), i%2 ? '0' : '1');
        for (std::size_t bit=0;bit<code128_bits.size();++bit) if (code128_bits[bit]=='1')
            for (int y=40;y<110;++y) for (int dx=0;dx<2;++dx)
                filtered_canvas[static_cast<std::size_t>(y)*480+40+bit*2+dx]=0;
        const miraOCR::Frame filtered_frame{filtered_canvas.data(),480,1440,480,
                                           miraOCR::PixelFormat::Gray8};
        miraOCR::ScanOptions code_only;
        code_only.formats = {"code_128"};
        require(find_code(scanner.scan(filtered_frame,code_only),"code_128","AB") != nullptr,
                "Fixture del filtro formato senza Code128 leggibile");
        require(find_code(scanner.scan(filtered_frame,ean_only),"ean_13",ean) != nullptr,
                "Filtro EAN foto perso quando Code128 non richiesto occupa il budget lineare");
        const miraOCR::Frame ean_roi{combined.data() + static_cast<std::size_t>(60) * combined_width + 8,
                                    width, height, combined_width, miraOCR::PixelFormat::Gray8};
        const auto roi_codes = scanner.scan(ean_roi, native_options);
        require(find_code(roi_codes, "ean_13", ean) != nullptr,
                "ROI Gray8 con stride del frame originale non leggibile");
        miraOCR::ArSession ar_session;
        ar_session.process(combined_frame, 1000, multi_options);
        const auto ar_codes = ar_session.process(combined_frame, 1040, multi_options);
        const auto* ar_ean = find_code(ar_codes, "ean_13", ean);
        const auto* ar_qr = find_code(ar_codes, "qr_code", "OCRCPP-QR-TEST");
        require(ar_ean && ar_ean->stable && ar_qr && ar_qr->stable,
                "La sessione AR non stabilizza entrambi i codici");

        const int twins_width = qr_width * 2 + 56;
        const int twins_height = qr_height + 16;
        std::vector<std::uint8_t> twins(static_cast<std::size_t>(twins_width) * twins_height, 255);
        for (int y = 0; y < qr_height; ++y) {
            const auto* source = qr_pixels.data() + static_cast<std::size_t>(y) * qr_width;
            auto* target = twins.data() + static_cast<std::size_t>(y + 8) * twins_width;
            std::copy_n(source, qr_width, target + 8);
            std::copy_n(source, qr_width, target + qr_width + 40);
        }
        const miraOCR::Frame twins_frame{twins.data(), twins_width, twins_height,
                                        twins_width, miraOCR::PixelFormat::Gray8};
        multi_options.formats = {"qr_code"};
        const auto twins_codes = scanner.scan(twins_frame, multi_options);
        const auto twin_count = std::count_if(twins_codes.begin(), twins_codes.end(), [](const auto& code) {
            return code.format == "qr_code" && code.text == "OCRCPP-QR-TEST";
        });
        require(twin_count == 2, "Due QR uguali in posizioni diverse non sono entrambi restituiti");
        miraOCR::ArSession twins_session;
        twins_session.process(twins_frame, 2000, multi_options);
        const auto twin_tracks = twins_session.process(twins_frame, 2040, multi_options);
        const auto stable_twin_count = std::count_if(twin_tracks.begin(), twin_tracks.end(), [](const auto& code) {
            return code.format == "qr_code" && code.text == "OCRCPP-QR-TEST" && code.stable;
        });
        require(stable_twin_count == 2, "Il tracking AR unisce due QR distinti con lo stesso testo");

        miraOCR::Tracker tracker(2, 1500);
        const auto first = tracker.update({*native_ean}, 1000);
        require(!first.empty() && !first.front().stable, "Il primo frame risulta gia stabile");
        const auto second = tracker.update({*native_ean}, 1040);
        const auto* stable = find_code(second, "ean_13", ean);
        require(stable != nullptr && stable->stable && stable->hits >= 2,
                "Il codice non si stabilizza al secondo frame");
        require(tracker.update({}, 2600).empty(), "Il track non scade dopo il TTL");

        bool rejected = false;
        try {
            scanner.scan(miraOCR::Frame{}, native_options);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Un frame nullo e' stato accettato");

        std::cout << "OK EAN-13 " << ean << ": nativo, box, tracking e input invalido";
        std::cout << ", multi formato e QR";
        std::cout << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL smoke miraOCR: " << error.what() << '\n';
        return 1;
    }
}
