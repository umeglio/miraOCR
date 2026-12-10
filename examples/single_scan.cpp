#include "miraOCR.hpp"

#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string next_token(std::istream& in) {
    std::string token;
    while (in >> token) {
        if (!token.empty() && token[0] == '#') {
            in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            continue;
        }
        return token;
    }
    throw std::runtime_error("header PGM incompleto");
}

int number(std::istream& in) {
    const std::string value = next_token(in);
    size_t read = 0;
    const int n = std::stoi(value, &read);
    if (read != value.size()) throw std::runtime_error("numero PGM non valido");
    return n;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Uso: miraocr_scan immagine.pgm [--native] [--all] [--photo] [--format=qr_code|ean_13|...]\n";
        return 2;
    }
    try {
        std::ifstream in(argv[1], std::ios::binary);
        if (!in) throw std::runtime_error("impossibile aprire il file");
        if (next_token(in) != "P5") throw std::runtime_error("richiesto PGM binario P5 gray8");
        const int width = number(in), height = number(in), max_value = number(in);
        if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || max_value != 255)
            throw std::runtime_error("dimensioni PGM o max_value non validi");
        in.get(); // separatore tra header e pixel
        std::vector<std::uint8_t> pixels(static_cast<size_t>(width) * height);
        in.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        if (static_cast<size_t>(in.gcount()) != pixels.size()) throw std::runtime_error("pixel PGM incompleti");

        miraOCR::ScanOptions options;
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--native") options.engine = miraOCR::Engine::NativeEan;
            else if (arg == "--all") options.mode = miraOCR::Mode::AugmentedReality;
            else if (arg == "--photo") options.thorough_photo = true;
            else if (arg.rfind("--format=", 0) == 0) options.formats.push_back(arg.substr(9));
            else throw std::runtime_error("opzione sconosciuta: " + arg);
        }
        const miraOCR::Frame frame{pixels.data(), width, height, width, miraOCR::PixelFormat::Gray8};
        const auto codes = miraOCR::Scanner{}.scan(frame, options);
        for (const auto& code : codes) {
            std::cout << code.format << '\t' << code.text << '\t'
                      << code.box.x << ',' << code.box.y << ',' << code.box.w << ',' << code.box.h << '\n';
        }
        return codes.empty() ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Errore: " << e.what() << '\n';
        return 2;
    }
}
