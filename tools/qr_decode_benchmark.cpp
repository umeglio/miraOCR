// Benchmark riproducibile del solo decoder dei moduli QR (frame già campionato).
// Da miraOCR: g++ -std=c++17 -O3 -DNDEBUG -I . tools/qr_decode_benchmark.cpp -o miraocr_qr_decode_benchmark.exe
// Condivide le fixture statiche con lo smoke; nessuna libreria esterna.
#define MIRAOCR_QR_FIXTURE_ONLY
#include "../tests/qr_decode_smoke.cpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Case {
    const char* name;
    int side;
    int iterations;
    std::vector<std::uint8_t> modules;
    std::string expected;
};

double run_round(const Case& item, int iterations, std::uint64_t& checksum) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (int i = 0; i < iterations; ++i) {
        miraOCR::detail::QrPayload payload;
        if (!miraOCR::detail::decode_qr_modules(item.modules, item.side, payload) ||
            payload.text != item.expected)
            throw std::runtime_error(std::string("decodifica fallita: ") + item.name);
        checksum += payload.text.size();
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    return static_cast<double>(elapsed) / iterations / 1000.0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        int multiplier = 1;
        if (argc > 2) throw std::invalid_argument("uso: qr_decode_benchmark [moltiplicatore 1..100]");
        if (argc == 2) {
            const std::string arg = argv[1];
            const auto result = std::from_chars(arg.data(), arg.data()+arg.size(), multiplier);
            if (result.ec != std::errc{} || result.ptr != arg.data()+arg.size() ||
                multiplier < 1 || multiplier > 100)
                throw std::invalid_argument("moltiplicatore non valido (1..100)");
        }
        const std::vector<Case> cases = {
            {"v1-M",21,10000,sample(),"OCRCPP-QR-TEST"},
            {"v10-Q",57,2000,unpack_fixture(kPackedV10,57),"qr-v10-Q-mi"},
            {"v40-H",177,100,unpack_fixture(kPackedV40,177),"qr-v40-H-data"}
        };
        std::uint64_t checksum = 0;
        std::cout << "QR Model 2: solo decode_qr_modules; frame gia campionato; 5 round a caldo\n";
        for (const auto& item : cases) {
            const int count = item.iterations * multiplier;
            run_round(item,std::min(100,count),checksum);
            std::vector<double> samples;
            samples.reserve(5);
            for (int round = 0; round < 5; ++round) samples.push_back(run_round(item,count,checksum));
            std::sort(samples.begin(),samples.end());
            std::cout << item.name << " " << item.side << "x" << item.side
                      << " iterazioni/round=" << count << " min_us=" << std::fixed << std::setprecision(3)
                      << samples.front() << " mediana_us=" << samples[2]
                      << " max_us=" << samples.back() << '\n';
        }
        std::cout << "checksum=" << checksum << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
